/* The blackbox (#43): see blackbox.h.

   Two producers, one writer:
   - The IMU task's tap (imu_tap()) frames each read's raw samples as an
     HBB_IMU record and copies it into `ring`, a single-producer,
     single-consumer buffer. Nothing else: no lock, no flash.
   - The servo stage wakes the blackbox task after every frame. That task
     writes an HBB_STATE record, moves what's in the ring to the flash,
     and once a second writes HBB_STATS. It's the only one that writes
     the log, at background priority, through log_storage's lock.

   The ring holds whole records, so what goes to the flash is already
   framed. head and tail only grow; their difference is what's in it. */
#include "board_features.h"
#if HELM_FEATURE_BLACKBOX && HELM_HAS_SPI_NAND

#include "blackbox.h"

#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "attitude_task.h"
#include "board.h"
#include "flashlog.h"
#include "hbb.h"
#include "imu.h"
#include "mapping.h"
#include "params.h"
#include "rx.h"
#include "servo.h"
#include "task.h"
#include "task_priorities.h"

#ifndef HELM_BLACKBOX_RING_BYTES
#define HELM_BLACKBOX_RING_BYTES 32768U
#endif
#define RING_BYTES HELM_BLACKBOX_RING_BYTES
#define MAX_IMU_SAMPLES 128U /* the most one read gives (icm42688p.c's FIFO) */
#define STATS_EVERY_MS 1000U
#define WAKE_TIMEOUT_MS 25U /* longer than the slowest servo frame */

/* The switch is on above the middle of the channel's upper half. */
#define SWITCH_ON_RAW (RX_CHANNEL_RAW_CENTER + (RX_CHANNEL_RAW_MAX - RX_CHANNEL_RAW_CENTER) / 2U)

static uint8_t ring[RING_BYTES];
static uint32_t head; /* written by the IMU task */
static uint32_t tail; /* written by the blackbox task */
static bool volatile capturing;
static uint32_t volatile droppedRecords;
static uint32_t volatile droppedBytes;
static uint32_t volatile ringPeak; /* the most the ring has held this log */

static TaskHandle_t task;
static bool volatile logging;
static uint32_t volatile logId;
static bool volatile wantStart;
static bool volatile wantStop;
static char const *volatile lastStopReason = "";

/* ---- The IMU task's side ---- */

static uint8_t imuRecord[HBB_RECORD_HEADER_BYTES + 12U + MAX_IMU_SAMPLES * 12U];

static void ring_put(uint32_t at, uint8_t const *src, uint32_t n) {
    uint32_t const i = at % RING_BYTES;
    uint32_t const first = n < RING_BYTES - i ? n : RING_BYTES - i;
    memcpy(&ring[i], src, first);
    memcpy(ring, &src[first], n - first);
}

static void imu_tap(uint32_t first, int16_t const (*raw)[6], uint16_t count, bool overflowed) {
    if (!capturing) {
        return;
    }
    HbbWriter w;
    hbb_writer_init(&w, imuRecord, sizeof(imuRecord));
    if (!hbb_put_imu(&w, first, (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS), overflowed, raw,
                     count > MAX_IMU_SAMPLES ? MAX_IMU_SAMPLES : count)) {
        droppedRecords++;
        return;
    }
    uint32_t const h = head;
    uint32_t const used = h - __atomic_load_n(&tail, __ATOMIC_ACQUIRE);
    if (RING_BYTES - used < w.len) {
        droppedRecords++;
        droppedBytes += (uint32_t)w.len;
        return;
    }
    ring_put(h, imuRecord, (uint32_t)w.len);
    __atomic_store_n(&head, h + (uint32_t)w.len, __ATOMIC_RELEASE);
    if (used + w.len > ringPeak) {
        ringPeak = used + (uint32_t)w.len;
    }
}

/* ---- The blackbox task's side ---- */

static uint8_t out[4096]; /* header and params, a state, stats */
static uint32_t flashDropped;

static uint32_t now_ms(void) {
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

/* Moves everything in the ring to the log. */
static FlashLogResult drain(void) {
    uint32_t const h = __atomic_load_n(&head, __ATOMIC_ACQUIRE);
    uint32_t t = tail;
    FlashLogResult r = FLASHLOG_OK;
    while (t != h && r == FLASHLOG_OK) {
        uint32_t const i = t % RING_BYTES;
        uint32_t const n = h - t < RING_BYTES - i ? h - t : RING_BYTES - i;
        r = flashlog_append(&ring[i], n);
        if (r != FLASHLOG_OK) {
            flashDropped += h - t;
            t = h;
            break;
        }
        t += n;
    }
    __atomic_store_n(&tail, t, __ATOMIC_RELEASE);
    return r;
}

static FlashLogResult write_out(HbbWriter const *w) {
    FlashLogResult const r = flashlog_append(w->buf, (uint32_t)w->len);
    if (r != FLASHLOG_OK) {
        flashDropped += (uint32_t)w->len;
    }
    return r;
}

static void fill_header(HbbHeader *h) {
    memset(h, 0, sizeof(*h));
    snprintf(h->board, sizeof(h->board), "%s", HELM_BOARD_NAME);
    snprintf(h->firmware, sizeof(h->firmware), "%s", HELM_FW_REV);
    h->startMs = now_ms();
    h->imuRateHz = (uint32_t)imu_rate_hz();
    h->imuMeasuredMilliHz = (uint32_t)(imu_measured_rate_hz() * 1000.0f);
    h->framePeriodUs = servo_frame_period_us();
    imu_raw_scale(&h->accelGPerLsb, &h->gyroDpsPerLsb);
    float const chipToBoard[3][3] = HELM_IMU_CHIP_TO_BOARD;
    memcpy(h->chipToBoard, chipToBoard, sizeof(chipToBoard));
    imu_get_rotation(h->rotation, &h->calibrated);
    imu_get_bias(h->gyroBiasDps);
}

static FlashLogResult write_header(void) {
    static HbbHeader h;
    fill_header(&h);
    HbbWriter w;
    hbb_writer_init(&w, out, sizeof(out));
    hbb_put_header(&w, &h);
    hbb_params_begin(&w, (uint16_t)PARAM_COUNT);
    for (uint16_t i = 0; i < PARAM_COUNT; i++) {
        uint32_t v = 0U;
        param_get_u32((ParamId)i, &v);
        hbb_params_add(&w, g_paramDefs[i].name, v);
    }
    hbb_params_end(&w);
    return write_out(&w);
}

static FlashLogResult write_state(void) {
    static MappingFrame m;
    static ServoFrame s;
    static AttitudeEstimate a;
    static RxLinkStats link;
    static HbbState st;
    mapping_get_latest(&m);
    servo_get_latest(&s);
    attitude_get_latest(&a);
    memset(&st, 0, sizeof(st));
    st.tickMs = now_ms();
    st.pitchDeg = a.pitch_deg;
    st.rollDeg = a.roll_deg;
    st.pitchRateDps = a.pitch_rate_dps;
    st.rollRateDps = a.roll_rate_dps;
    st.attitudeStatus = (uint8_t)a.status;
    st.trust = a.trust;
    st.rxStatus = (uint8_t)m.status;
    st.pitchMode = (uint8_t)m.pitchMode;
    st.pitchTarget = m.pitchTarget;
    st.channelCount = RX_MAX_CHANNELS < HBB_MAX_CHANNELS ? RX_MAX_CHANNELS : HBB_MAX_CHANNELS;
    memcpy(st.channels, m.channels, st.channelCount * sizeof(uint16_t));
    st.servoCount = HELM_SERVO_COUNT < HBB_MAX_SERVOS ? HELM_SERVO_COUNT : HBB_MAX_SERVOS;
    memcpy(st.servos, s.servos, st.servoCount * sizeof(uint16_t));
#if HELM_HAS_CRSF_UART
    if (rx_crsf_link_stats(&link) && link.valid) {
        st.linkValid = true;
        st.rssi1Dbm = link.uplink_rssi1_dbm;
        st.rssi2Dbm = link.uplink_rssi2_dbm;
        st.linkQuality = link.uplink_lq;
        st.snrDb = link.uplink_snr_db;
        st.downRssiDbm = link.downlink_rssi_dbm;
        st.downLinkQuality = link.downlink_lq;
    }
#endif
    HbbWriter w;
    hbb_writer_init(&w, out, sizeof(out));
    hbb_put_state(&w, &st);
    return write_out(&w);
}

static FlashLogResult write_stats(void) {
    HbbStats const st = {now_ms(), droppedRecords, droppedBytes, (uint32_t)(imu_measured_rate_hz() * 1000.0f),
                         flashDropped};
    HbbWriter w;
    hbb_writer_init(&w, out, sizeof(out));
    hbb_put_stats(&w, &st);
    return write_out(&w);
}

static void begin_log(void) {
    if (!log_storage_lock()) {
        lastStopReason = "no flash chip";
        return;
    }
    uint32_t id = 0U;
    FlashLogResult r = flashlog_begin(&id);
    if (r == FLASHLOG_OK) {
        droppedRecords = 0U;
        droppedBytes = 0U;
        ringPeak = 0U;
        flashDropped = 0U;
        __atomic_store_n(&tail, __atomic_load_n(&head, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
        r = write_header();
    }
    if (r == FLASHLOG_OK) {
        logId = id;
        logging = true;
        capturing = true;
        lastStopReason = "";
    } else {
        if (flashlog_writing()) {
            (void)flashlog_end();
        }
        lastStopReason = flashlog_result_name(r);
    }
    log_storage_unlock();
}

static void end_log(char const *reason) {
    capturing = false;
    if (log_storage_lock()) {
        (void)drain();
        (void)write_stats();
        (void)flashlog_end();
        log_storage_unlock();
    }
    logging = false;
    lastStopReason = reason;
}

/* The switch on log.switch.ch: its changes start and stop logging, and so
   does it being on when its channel first comes in. Ignored while the
   receiver is in failsafe: a lost link doesn't stop a log. Reads the
   channel itself for now; #162 moves it into the mapping as a function. */
static void follow_switch(void) {
    static int8_t last = -1; /* unknown */
    uint32_t ch = PARAM_CH_NONE;
    param_get_u32(PARAM_LOG_SWITCH_CH, &ch);
    if (ch == PARAM_CH_NONE || ch > RX_MAX_CHANNELS) {
        last = -1;
        return;
    }
    static MappingFrame m;
    mapping_get_latest(&m);
    if (m.status != RX_STATUS_OK) {
        return;
    }
    int8_t const on = m.channels[ch - 1U] > SWITCH_ON_RAW ? 1 : 0;
    if (on != last) {
        if (on) {
            wantStart = true;
        } else if (last == 1) {
            wantStop = true;
        }
        last = on;
    }
}

static void blackbox_task(void *arg) {
    (void)arg;
    imu_set_raw_listener(imu_tap);
    servo_set_frame_listener(xTaskGetCurrentTaskHandle());
    uint32_t lastStats = now_ms();

    for (;;) {
        bool const frame = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(WAKE_TIMEOUT_MS)) > 0U;
        follow_switch();

        /* Cleared once done: blackbox_command() waits for that. */
        if (wantStop) {
            if (logging) {
                end_log("stopped");
            }
            wantStart = false;
            wantStop = false;
        }
        if (wantStart) {
            if (!logging) {
                begin_log();
                lastStats = now_ms();
            }
            wantStart = false;
        }
        if (!logging || !log_storage_lock()) {
            continue;
        }
        FlashLogResult r = frame ? write_state() : FLASHLOG_OK;
        if (r == FLASHLOG_OK) {
            r = drain();
        }
        if (r == FLASHLOG_OK && now_ms() - lastStats >= STATS_EVERY_MS) {
            lastStats = now_ms();
            r = write_stats();
        }
        log_storage_unlock();
        if (r != FLASHLOG_OK) {
            end_log(r == FLASHLOG_FULL ? "flash full" : flashlog_result_name(r));
        }
    }
}

void blackbox_start(void) {
    xTaskCreate(blackbox_task, "blackbox", configMINIMAL_STACK_SIZE * 2, NULL, TASK_PRIO_BACKGROUND, &task);
}

bool blackbox_logging(void) {
    return logging;
}

/* ---- The CLI ---- */

static char line[112];

static void print_status(LogStoragePrint print) {
    if (logging) {
        snprintf(line, sizeof(line), "logging: id=%lu dropped=%lu records (%lu bytes) ring_peak=%lu/%lu\r\n",
                 (unsigned long)logId, (unsigned long)droppedRecords, (unsigned long)droppedBytes,
                 (unsigned long)ringPeak, (unsigned long)RING_BYTES);
    } else {
        snprintf(line, sizeof(line), "not logging%s%s\r\n", lastStopReason[0] != '\0' ? ": " : "", lastStopReason);
    }
    print(line);
}

void blackbox_command(char const *args, LogStoragePrint print) {
    bool const start = strcmp(args, "start") == 0;
    bool const stop = strcmp(args, "stop") == 0;
    if (start || stop) {
        if (start) {
            wantStart = true;
        } else {
            wantStop = true;
        }
        for (int i = 0; i < 100 && (wantStart || wantStop); i++) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    print_status(print);
}

#endif /* HELM_FEATURE_BLACKBOX && HELM_HAS_SPI_NAND */
