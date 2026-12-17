#include "diag.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "board_features.h"
#include "rx.h"
#include "mapping.h"
#include "control.h"
#include "servo.h"
#include "shell.h"
#include "telemetry.h"
#if HELM_HAS_SPORT_UART
#include "sport.h"
#endif
/* Where the radio config protocol can answer over CRSF (#76). */
#define DIAG_CRSF_RADIO_CFG (HELM_FEATURE_RADIO_CFG && HELM_FEATURE_TELEMETRY_CRSF && HELM_HAS_CRSF_TX)
#if DIAG_CRSF_RADIO_CFG
#include "crsf_telemetry.h"
#endif
#include "imu.h"
#include "baro.h"
#include "gps.h"
#if HELM_HAS_BATTERY_SENSE
#include "battery.h"
#endif
#if HELM_FEATURE_ATTITUDE
#include "attitude_task.h"
#endif
#if HELM_HAS_CPU_TEMP || HELM_HAS_HSE_MEASUREMENT
#include "board.h"
#endif
#if HELM_HAS_HSE_MEASUREMENT || configGENERATE_RUN_TIME_STATS
#include "board_hal.h" /* SystemCoreClock */
#endif
#if HELM_HAS_EXT_I2C
#include <math.h>
#include "mag.h"
#endif
#if HELM_HAS_SPI_NAND
#include "log_storage.h"
#endif

/* `pipeline`: the pulses the servo stage wrote, one per output
   (HELM_SERVO_COUNT), without a scope on a pin. */
static void diag_pipeline(void) {
    ServoFrame frame;
    servo_get_latest(&frame);

    char line[160];
    int n = snprintf(line, sizeof(line), "pipeline: status=%s servos=[",
                      frame.status == RX_STATUS_OK ? "OK" : "FAILSAFE");
    for (int i = 0; i < HELM_SERVO_COUNT && n < (int)sizeof(line); i++) {
        n += snprintf(line + n, sizeof(line) - n, "%s%u", i == 0 ? "" : " ", frame.servos[i]);
    }
    snprintf(line + n, sizeof(line) - n, "]\r\n");
    shell_print(line);
}

/* `rx`, second line: CRSF's link statistics, once a receiver has sent
   any (#9); nothing on a board without CRSF. RSSI per antenna in dBm, LQ
   (% of packets heard), SNR in dB, then the telemetry link back to the
   radio. */
__attribute__((noinline)) static void diag_rx_link(void) {
    RxLinkStats s;
    if (!rx_crsf_link_stats(&s)) {
        return;
    }
    char line[112];
    snprintf(line, sizeof(line),
             "rx: link rssi=%d/%d lq=%u snr=%d ant=%u mode=%u pwr=%u down_rssi=%d down_lq=%u down_snr=%d\r\n",
             s.uplink_rssi1_dbm, s.uplink_rssi2_dbm, s.uplink_lq, s.uplink_snr_db, s.active_antenna, s.rf_mode,
             s.uplink_tx_power, s.downlink_rssi_dbm, s.downlink_lq, s.downlink_snr_db);
    shell_print(line);
#if DIAG_CRSF_RADIO_CFG
    /* Radio config chunks in from the radio and replies out (#76). */
    snprintf(line, sizeof(line), "rx: radio cfg_in=%lu cfg_out=%lu\r\n", (unsigned long)rx_crsf_cfg_chunks_in(),
             (unsigned long)crsf_telemetry_cfg_chunks_out());
    shell_print(line);
#endif
}

/* `rx`: the receiver frame, with frame age and lost-frame count. A small
   age with FAILSAFE means the receiver sends its failsafe bit (e.g.
   transmitter off); a growing age means no frames at all. */
static void diag_rx(void) {
    RxFrame frame;
    rx_get_latest(&frame);

    char line[192];
    int n = snprintf(line, sizeof(line), "rx: status=%s frames=%lu last_frame_age_ms=%lu frame_loss_count=%lu ch=[",
                     frame.status == RX_STATUS_OK ? "OK" : "FAILSAFE", (unsigned long)frame.frame_count,
                     (unsigned long)frame.last_frame_age_ms, (unsigned long)frame.frame_loss_count);
    for (int i = 0; i < RX_MAX_CHANNELS && n < (int)sizeof(line); i++) {
        n += snprintf(line + n, sizeof(line) - n, "%s%u", i == 0 ? "" : " ", frame.channels[i]);
    }
    snprintf(line + n, sizeof(line) - n, "]\r\n");
    shell_print(line);
    diag_rx_link();
}

/* `mapping`: Pitch mode and target as mapping read them (#34). */
static const char *pitch_mode_name(PitchMode mode) {
    switch (mode) {
        case PITCH_MODE_OFF:
            return "OFF";
        case PITCH_MODE_LIMIT:
            return "LIMIT";
        case PITCH_MODE_ACTIVE:
            return "ACTIVE";
    }
    return "?";
}

static void diag_mapping(void) {
    MappingFrame frame;
    mapping_get_latest(&frame);

    char line[80];
    snprintf(line, sizeof(line), "mapping: status=%s pitch_mode=%-6s pitch_target=%u log_record=%s\r\n",
             frame.status == RX_STATUS_OK ? "OK" : "FAILSAFE", pitch_mode_name(frame.pitchMode),
             frame.pitchTarget, !frame.logValid ? "-" : (frame.logRecord ? "on" : "off"));
    shell_print(line);
}

/* `control`: the Pitch value control sends on, and whether it's valid
   (#35). */
static void diag_control(void) {
    ControlFrame frame;
    control_get_latest(&frame);

    char line[80];
    snprintf(line, sizeof(line), "control: status=%s pitch_active=%s pitch_output=%u\r\n",
             frame.status == RX_STATUS_OK ? "OK" : "FAILSAFE", frame.pitchActive ? "yes" : "no",
             frame.pitchOutput);
    shell_print(line);
#if HELM_FEATURE_TEST_FUNCTION
    snprintf(line, sizeof(line), "control: test_active=%s test_output=%u\r\n", frame.testActive ? "yes" : "no",
             frame.testOutput);
    shell_print(line);
#endif
}

/* `frame`: how long Control -> Output -> Servo takes against its lead
   time (#78). Reading it restarts the count. */
static void diag_frame(void) {
    ServoFrameStats stats;
    servo_frame_stats(&stats, true);

    char line[120];
    snprintf(line, sizeof(line), "frame: frames=%lu late=%lu timeouts=%lu max_us=%lu lead_us=%lu phase_us=%ld\r\n",
             (unsigned long)stats.frames, (unsigned long)stats.late, (unsigned long)stats.timeouts,
             (unsigned long)stats.max_us, (unsigned long)stats.lead_us, (long)stats.phase_us);
    shell_print(line);
}

/* Deliberately never yields or blocks -- see diag_wedge()'s comment
   below for what this proves. */
static void wedge_task(void *arg) {
    (void)arg;
    for (;;) {
    }
}

/* `wedge`: a task at the highest priority that never yields, starving the
   supervisor, so the watchdog must reset the board
   (.docs/architecture/module-architecture.md, "Crash safety"). There is
   no way back but that reset. Bench-checked on both boards (#5, #11). */
static void diag_wedge(void) {
    shell_print("wedging a task above supervisor priority -- IWDG should reset the board shortly...\r\n");
    xTaskCreate(wedge_task, "wedge", configMINIMAL_STACK_SIZE, NULL, configMAX_PRIORITIES - 1, NULL);
}

/* `wedge <task>` (#80): suspends one task, so a single stuck stage can be
   tried without starving the supervisor. Only a reset undoes it. */
static void diag_wedge_one(const char *name) {
    TaskHandle_t const task = strlen(name) < configMAX_TASK_NAME_LEN ? xTaskGetHandle(name) : NULL;
    if (task == NULL) {
        shell_print("wedge: no such task\r\n");
        return;
    }
    shell_print("suspending task, reset to undo\r\n");
    vTaskDelay(pdMS_TO_TICKS(50));
    vTaskSuspend(task);
}

/* No default case: -Wswitch flags a field without a name. */
static const char *telemetry_field_name(TelemetryField field) {
    switch (field) {
        case TELEM_FIELD_TEST:
            return "test";
        case TELEM_FIELD_BARO_PRESSURE:
            return "baro_pa";
        case TELEM_FIELD_BARO_TEMPERATURE:
            return "baro_degc";
        case TELEM_FIELD_BATTERY_VOLTAGE:
            return "batt_v";
        case TELEM_FIELD_BATTERY_CURRENT:
            return "batt_a";
        case TELEM_FIELD_GPS_LATITUDE:
            return "gps_lat";
        case TELEM_FIELD_GPS_LONGITUDE:
            return "gps_lon";
        case TELEM_FIELD_GPS_ALTITUDE:
            return "gps_alt_m";
        case TELEM_FIELD_GPS_SPEED:
            return "gps_speed_mps";
        case TELEM_FIELD_GPS_COURSE:
            return "gps_course";
        case TELEM_FIELD_GPS_SATELLITES:
            return "gps_sats";
        case TELEM_FIELD_GPS_DATE:
            return "gps_date";
        case TELEM_FIELD_GPS_TIME:
            return "gps_time";
        case TELEM_FIELD_PITCH_MODE:
            return "pitch_mode";
        case TELEM_FIELD_PITCH_TARGET:
            return "pitch_target";
        case TELEM_FIELD_ATTITUDE_PITCH:
            return "att_pitch";
        case TELEM_FIELD_ATTITUDE_ROLL:
            return "att_roll";
        case TELEM_FIELD_SYS_AWAKE:
            return "sys_awake_pct";
        case TELEM_FIELD_LOG_STATE:
            return "log_state";
        case TELEM_FIELD_LOG_FLASH_USED:
            return "log_flash_pct";
        case TELEM_FIELD_MAG_HEADING:
            return "mag_heading";
        case TELEM_FIELD_COUNT:
            break;
    }
    return "?";
}

static const char *telemetry_status_name(TelemetryStatus status) {
    switch (status) {
        case TELEM_STATUS_OK:
            return "OK";
        case TELEM_STATUS_STALE:
            return "STALE";
        case TELEM_STATUS_FAILED:
            return "FAILED";
        default:
            return "?";
    }
}

/* For every sensor, so not gated on HELM_HAS_IMU. */
static const char *sensor_status_name(SensorStatus status) {
    switch (status) {
        case SENSOR_STATUS_OK:
            return "OK";
        case SENSOR_STATUS_STALE:
            return "STALE";
        case SENSOR_STATUS_FAILED:
            return "FAILED";
        default:
            return "?";
    }
}

/* `telemetry`: every value in the table, with status and age. Fixed point
   by integer math: printf's float support isn't confirmed on this
   toolchain. 2 decimals, 5 for latitude and longitude (~1 m). */
static void format_fixed(char *buf, size_t size, float value, bool fiveDecimals) {
    uint32_t const scale = fiveDecimals ? 100000U : 100U;
    float const magnitude = value < 0.0f ? -value : value;
    uint32_t const scaled = (uint32_t)(magnitude * (float)scale + 0.5f);
    if (fiveDecimals) {
        snprintf(buf, size, "%s%lu.%05lu", value < 0.0f ? "-" : "", (unsigned long)(scaled / scale),
                 (unsigned long)(scaled % scale));
    } else {
        snprintf(buf, size, "%s%lu.%02lu", value < 0.0f ? "-" : "", (unsigned long)(scaled / scale),
                 (unsigned long)(scaled % scale));
    }
}

static void diag_telemetry(void) {
    for (int i = 0; i < TELEM_FIELD_COUNT; i++) {
        TelemetryEntry entry;
        telemetry_get((TelemetryField)i, &entry);

        char value[24];
        format_fixed(value, sizeof(value), entry.value,
                     i == TELEM_FIELD_GPS_LATITUDE || i == TELEM_FIELD_GPS_LONGITUDE);

        uint32_t now_ms = (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
        char line[96];
        snprintf(line, sizeof(line), "telemetry: %-8s value=%s status=%-6s age_ms=%lu\r\n",
                 telemetry_field_name((TelemetryField)i), value,
                 telemetry_status_name(entry.status),
                 (unsigned long)(now_ms - entry.last_updated_ms));
        shell_print(line);
    }
}

#if HELM_HAS_SPORT_UART
/* `sport`: polls seen, polls for Helm, radio config chunks in and out.
   Tells "receiver not polling" from "polling, but never Helm's ID" from
   working (#18), and whether radio config requests arrive (#76). */
static void diag_sport(void) {
    uint32_t markers, matches, cfgIn, cfgOut;
    sport_get_counters(&markers, &matches);
    sport_get_cfg_counters(&cfgIn, &cfgOut);

    char line[112];
    snprintf(line, sizeof(line), "sport: poll_markers=%lu poll_matches=%lu cfg_in=%lu cfg_out=%lu\r\n",
             (unsigned long)markers, (unsigned long)matches, (unsigned long)cfgIn, (unsigned long)cfgOut);
    shell_print(line);
}
#endif

#if HELM_HAS_GPS_UART_TRANSPORT
/* `gps`: bytes, valid sentences and dropped bytes; then each sentence ID
   with its count and average rate since the first sentence (GGA's rate is
   the module's update rate), and the module's last TXT texts (gps.h).
   Static copies: only the CLI calls this, and they'd crowd its frame. */
static void diag_gps(void) {
    static GpsSentenceCount counts[GPS_MAX_SENTENCE_IDS];
    static char texts[GPS_MAX_TEXTS][GPS_TEXT_LEN];

    uint32_t bytesReceived, validSentences, bytesDropped;
    gps_get_counters(&bytesReceived, &validSentences, &bytesDropped);

    char line[96];
    snprintf(line, sizeof(line), "gps: bytes=%lu valid_sentences=%lu dropped=%lu\r\n", (unsigned long)bytesReceived,
             (unsigned long)validSentences, (unsigned long)bytesDropped);
    shell_print(line);

    GpsFix fix;
    gps_get_latest(&fix);
    if (fix.time_valid) {
        snprintf(line, sizeof(line), "gps: utc 20%02u-%02u-%02u %02u:%02u:%02u\r\n", fix.utc_year, fix.utc_month,
                 fix.utc_day, fix.utc_hour, fix.utc_min, fix.utc_sec);
    } else {
        snprintf(line, sizeof(line), "gps: utc not known yet (needs a valid RMC)\r\n");
    }
    shell_print(line);

    uint32_t other = 0;
    uint32_t sinceMs = 0;
    uint8_t const n = gps_get_sentence_counts(counts, GPS_MAX_SENTENCE_IDS, &other, &sinceMs);
    uint32_t const nowMs = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    uint32_t const spanMs = nowMs > sinceMs ? nowMs - sinceMs : 0U;
    for (uint8_t i = 0; i < n; i++) {
        /* Tenths of a sentence per second. */
        uint32_t const rateX10 = spanMs ? (uint32_t)(((uint64_t)counts[i].count * 10000U) / spanMs) : 0U;
        snprintf(line, sizeof(line), "gps: %-6s count=%lu rate=%lu.%lu/s\r\n", counts[i].id,
                 (unsigned long)counts[i].count, (unsigned long)(rateX10 / 10U), (unsigned long)(rateX10 % 10U));
        shell_print(line);
    }
    if (other != 0U) {
        snprintf(line, sizeof(line), "gps: (more IDs) count=%lu\r\n", (unsigned long)other);
        shell_print(line);
    }

    uint8_t const t = gps_get_texts(texts, GPS_MAX_TEXTS);
    for (uint8_t i = 0; i < t; i++) {
        snprintf(line, sizeof(line), "gps: text \"%s\"\r\n", texts[i]);
        shell_print(line);
    }
}
#endif

#if HELM_HAS_IMU
/* `imu`: the latest sample in boat axes, milli-g and milli-deg/s, and the
   calibration. Gated on HELM_HAS_IMU because the queue only exists after
   imu_start(): peeking a NULL queue would fail configASSERT and reset
   the board. */
static void diag_imu(void) {
    ImuSample sample;
    imu_get_latest(&sample);

    char line[128];
    snprintf(line, sizeof(line),
             "imu: status=%-6s accel_mg=[%ld %ld %ld] gyro_mdps=[%ld %ld %ld]\r\n",
             sensor_status_name(sample.status), (long)(sample.accel_g[0] * 1000.0f),
             (long)(sample.accel_g[1] * 1000.0f), (long)(sample.accel_g[2] * 1000.0f),
             (long)(sample.gyro_dps[0] * 1000.0f), (long)(sample.gyro_dps[1] * 1000.0f),
             (long)(sample.gyro_dps[2] * 1000.0f));
    shell_print(line);

    float bias[3];
    imu_get_bias(bias);
    snprintf(line, sizeof(line), "imu: calibrated=%s bias=%s [%ld %ld %ld] temp_mdegc=%ld\r\n",
             sample.calibrated ? "yes" : "no", imu_bias_measured() ? "measured" : "saved",
             (long)(bias[0] * 1000.0f), (long)(bias[1] * 1000.0f), (long)(bias[2] * 1000.0f),
             (long)(sample.temperature_c * 1000.0f));
    shell_print(line);

    /* The accelerometer offset in use (#173), chip axes. */
    int32_t accelOffset[2];
    imu_get_accel_offset_mg(accelOffset);
    snprintf(line, sizeof(line), "imu: acc_off_mg=[%ld %ld]\r\n", (long)accelOffset[0], (long)accelOffset[1]);
    shell_print(line);

    /* The chip's sample rate against the board's clock (#49), and how
       many samples the latest one is the mean of: 0 until 10 s are in,
       and on a chip read one sample at a time. */
    float const rate = imu_measured_rate_hz();
    snprintf(line, sizeof(line), "imu: rate_mhz=%ld per_read=%ld\r\n", (long)(rate * 1000.0f),
             (long)(sample.dt_s * rate + 0.5f));
    shell_print(line);

    /* Restarts after the chip was found no longer configured (#175), and
       the two config registers it read the last time. */
    uint8_t seen[2];
    uint32_t const lost = imu_config_lost(seen);
    snprintf(line, sizeof(line), "imu: config_lost=%lu last=[0x%02X 0x%02X]\r\n", (unsigned long)lost,
             (unsigned)seen[0], (unsigned)seen[1]);
    shell_print(line);
}
#endif

/* `temp`: every temperature the board can read, in deg C, "-" where a
   sensor is missing or FAILED. Each is its chip's own die: warmer than
   the board, and much warmer than the air. */
static void temp_part(char *line, size_t size, char const *name, bool ok, float value) {
    char num[16] = "-";
    if (ok) {
        format_fixed(num, sizeof(num), value, false);
    }
    size_t const n = strlen(line);
    snprintf(line + n, size - n, " %s=%s", name, num);
}

#if HELM_HAS_HSE_MEASUREMENT
/* `clock`: the crystal as measured at boot against the internal
   oscillator, and whether the board runs on it. On a board whose crystal
   isn't confirmed (nexus_xr), the first thing to check. */
static void diag_clock(void) {
    char line[96];
    uint32_t const khz = board_hse_measured_khz();
    snprintf(line, sizeof(line), "clock: hse_khz=%lu source=%s core_hz=%lu\r\n", (unsigned long)khz,
             board_clock_on_hse() ? "HSE" : (khz == 0U ? "HSI (no crystal answer)" : "HSI (crystal not 8 MHz)"),
             (unsigned long)SystemCoreClock);
    shell_print(line);
}
#endif

static void diag_temp(void) {
    char line[96] = "temp_degc:";
    float value = 0.0f;
    bool ok = false;
#if HELM_HAS_CPU_TEMP
    ok = board_cpu_temp_read_c(&value);
#endif
    temp_part(line, sizeof(line), "cpu", ok, value);

    ok = false;
#if HELM_HAS_IMU
    ImuSample imu;
    imu_get_latest(&imu);
    ok = imu.status == SENSOR_STATUS_OK;
    value = imu.temperature_c;
#endif
    temp_part(line, sizeof(line), "imu", ok, value);

    ok = false;
#if HELM_HAS_BARO
    BaroSample baro;
    baro_get_latest(&baro);
    ok = baro.status == SENSOR_STATUS_OK;
    value = baro.temperature_c;
#endif
    temp_part(line, sizeof(line), "baro", ok, value);
    size_t const n = strlen(line);
    snprintf(line + n, sizeof(line) - n, "\r\n");
    shell_print(line);
}

/* `heap`: the FreeRTOS heap (#163). Tasks, queues and mutexes all come
   from it at start-up, and a shortfall halts the board before the CLI
   runs, so check min_ever after any change that adds one. Nothing should
   allocate after start-up: min_ever equal to free says so. */
static void diag_heap(void) {
    char line[72];
    snprintf(line, sizeof(line), "heap: total=%u free=%u min_ever=%u\r\n", (unsigned)configTOTAL_HEAP_SIZE,
             (unsigned)xPortGetFreeHeapSize(), (unsigned)xPortGetMinimumEverFreeHeapSize());
    shell_print(line);
}

#if HELM_HAS_BARO
/* `baro`: pressure in whole Pa, temperature in milli-degrees. Gated like
   `imu`. */
static void diag_baro(void) {
    BaroSample sample;
    baro_get_latest(&sample);

    char line[96];
    snprintf(line, sizeof(line), "baro: status=%-6s pressure_pa=%ld temp_mdegc=%ld\r\n",
             sensor_status_name(sample.status), (long)sample.pressure_pa,
             (long)(sample.temperature_c * 1000.0f));
    shell_print(line);
}
#endif

#if HELM_FEATURE_ATTITUDE
/* `attitude`: the estimator's pitch and roll (#49), their rates, and how
   much the accelerometer counted in the last step (trust, 0..1). */
__attribute__((noinline)) static void diag_attitude(void) {
    AttitudeEstimate e;
    attitude_get_latest(&e);
    static char p[16], r[16], pr[16], rr[16], t[16];
    format_fixed(p, sizeof(p), e.pitch_deg, false);
    format_fixed(r, sizeof(r), e.roll_deg, false);
    format_fixed(pr, sizeof(pr), e.pitch_rate_dps, false);
    format_fixed(rr, sizeof(rr), e.roll_rate_dps, false);
    format_fixed(t, sizeof(t), e.trust, false);
    static char line[128];
    snprintf(line, sizeof(line), "attitude: status=%-12s pitch=%s roll=%s pitch_dps=%s roll_dps=%s trust=%s\r\n",
             attitude_status_name(e.status), p, r, pr, rr, t);
    shell_print(line);
}
#endif

#if HELM_HAS_BATTERY_SENSE
/* `battery`: every voltage input by the board's own names, which one
   battery.input sends as the battery, and the current where there is a
   sensor. Static buffers: CLI task only, kept out of diag_dispatch's
   frame. */
__attribute__((noinline)) static void diag_battery(void) {
    BatterySample s;
    battery_get_latest(&s);

    static char line[128];
    static char num[16];
    snprintf(line, sizeof(line), "battery: status=%-6s", sensor_status_name(s.status));
    for (uint8_t i = 0; i < s.voltage_count; i++) {
        format_fixed(num, sizeof(num), s.voltages_v[i], false);
        size_t const n = strlen(line);
        snprintf(line + n, sizeof(line) - n, " %s=%sV", battery_voltage_name(i), num);
    }
    format_fixed(num, sizeof(num), s.voltage_v, false);
    size_t n = strlen(line);
    snprintf(line + n, sizeof(line) - n, " battery=%sV", num);
    if (s.has_current) {
        format_fixed(num, sizeof(num), s.current_a, false);
        n = strlen(line);
        snprintf(line + n, sizeof(line) - n, " current=%sA", num);
    }
    n = strlen(line);
    snprintf(line + n, sizeof(line) - n, "\r\n");
    shell_print(line);
}
#endif

#if HELM_HAS_EXT_I2C
/* `i2c`: which 7-bit addresses answer on mag.port's I2C bus
   (matek_h743: port H), each with its register 0x00, many chips' ID
   (IST8310: 0x10). For identifying a module before a driver claims it
   (#57). Takes turns on the bus with the mag task. */
__attribute__((noinline)) static void diag_i2c(void) {
    static uint8_t addrs[16];
    static uint8_t reg0[16];
    bool portOk = false;
    uint8_t const n = mag_scan_bus(addrs, reg0, (uint8_t)sizeof(addrs), &portOk);

    char line[72];
    if (!portOk) {
        shell_print("i2c ext: mag.port has no external I2C on this board\r\n");
        return;
    }
    for (uint8_t i = 0; i < n; i++) {
        snprintf(line, sizeof(line), "i2c ext: 0x%02X answers, reg 0x00 = 0x%02X\r\n", addrs[i], reg0[i]);
        shell_print(line);
    }
    snprintf(line, sizeof(line), "i2c ext: %u device(s)\r\n", n);
    shell_print(line);
}

/* `mag`: the compass field in uT, chip axes, and its total, which is
   the Earth's field when nothing magnetic is near (about 50 uT in
   Scandinavia). Then the driver's counters. Static buffers: CLI task
   only, and kept out of diag_dispatch's frame. */
__attribute__((noinline)) static void diag_mag(void) {
    MagSample sample;
    MagCounters c;
    mag_get_latest(&sample);
    mag_get_counters(&c);

    float const total = sqrtf(sample.field_ut[0] * sample.field_ut[0] + sample.field_ut[1] * sample.field_ut[1] +
                              sample.field_ut[2] * sample.field_ut[2]);
    static char x[16], y[16], z[16], t[16];
    format_fixed(x, sizeof(x), sample.field_ut[0], false);
    format_fixed(y, sizeof(y), sample.field_ut[1], false);
    format_fixed(z, sizeof(z), sample.field_ut[2], false);
    format_fixed(t, sizeof(t), total, false);

    static char line[112];
    snprintf(line, sizeof(line), "mag: status=%-6s x_ut=%s y_ut=%s z_ut=%s total_ut=%s\r\n",
             sensor_status_name(sample.status), x, y, z, t);
    shell_print(line);
    snprintf(line, sizeof(line), "mag: bound=%s addr=0x%02X reads_ok=%lu misses=%lu found=%lu\r\n",
             c.bound ? "yes" : "no", c.addr, (unsigned long)c.reads_ok, (unsigned long)c.misses,
             (unsigned long)c.found);
    shell_print(line);

    /* The heading (#177): magnetic, tilt-compensated, "-" without one. */
    if (sample.heading_valid) {
        format_fixed(t, sizeof(t), sample.heading_deg, false);
    } else {
        snprintf(t, sizeof(t), "-");
    }
    snprintf(line, sizeof(line), "mag: calibrated=%s heading_deg=%s\r\n", sample.calibrated ? "yes" : "no", t);
    shell_print(line);
}
#endif

#if configGENERATE_RUN_TIME_STATS
#define DIAG_TASKS_MAX 24
#define DIAG_TASKS_WINDOW_MS 1000

/* `tasks`: how much of the CPU each task took over one second. Two
   snapshots of FreeRTOS's per-task cycle counts, a second apart; each
   task's difference against the cycles the clock had in that second.
   Static: two snapshots of every task don't fit the CLI task's stack. */
static TaskStatus_t diagTasksNow[DIAG_TASKS_MAX];
static TaskStatus_t diagTasksSwap;
static struct {
    TaskHandle_t handle;
    uint32_t cycles;
} diagTasksBefore[DIAG_TASKS_MAX];

__attribute__((noinline)) static void diag_tasks(void) {
    UBaseType_t const nBefore = uxTaskGetSystemState(diagTasksNow, DIAG_TASKS_MAX, NULL);
    if (nBefore == 0) {
        shell_print("tasks: more tasks than DIAG_TASKS_MAX\r\n");
        return;
    }
    for (UBaseType_t i = 0; i < nBefore; i++) {
        diagTasksBefore[i].handle = diagTasksNow[i].xHandle;
        diagTasksBefore[i].cycles = diagTasksNow[i].ulRunTimeCounter;
    }
    TickType_t const t0 = xTaskGetTickCount();
    vTaskDelay(pdMS_TO_TICKS(DIAG_TASKS_WINDOW_MS));
    UBaseType_t const n = uxTaskGetSystemState(diagTasksNow, DIAG_TASKS_MAX, NULL);
    uint32_t const ms = (uint32_t)((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS);
    uint64_t const wall = (uint64_t)ms * (SystemCoreClock / 1000U);

    /* Each task's cycles in the window, in diagTasksNow's counter field;
       a task started inside the window counts from 0. */
    uint64_t counted = 0;
    for (UBaseType_t i = 0; i < n; i++) {
        uint32_t before = 0;
        for (UBaseType_t j = 0; j < nBefore; j++) {
            if (diagTasksBefore[j].handle == diagTasksNow[i].xHandle) {
                before = diagTasksBefore[j].cycles;
                break;
            }
        }
        diagTasksNow[i].ulRunTimeCounter -= before;
        counted += diagTasksNow[i].ulRunTimeCounter;
    }

    /* Per mille, so it prints as a percentage with one decimal. The cycle
       counter stops while the idle hook sleeps (WFI; seen on nexus_xr), so
       the cycles counted are the time awake and the rest is asleep.
       Interrupts count towards whichever task they interrupted, mostly
       IDLE's. */
    char line[72];
    unsigned const awakePm = wall ? (unsigned)(counted * 1000U / wall) : 0U;
    unsigned const asleepPm = awakePm < 1000U ? 1000U - awakePm : 0U;
    snprintf(line, sizeof(line), "tasks: window_ms=%lu cpu_mhz=%lu awake=%u.%u%% asleep=%u.%u%%\r\n",
             (unsigned long)ms, (unsigned long)(SystemCoreClock / 1000000U), awakePm / 10U, awakePm % 10U,
             asleepPm / 10U, asleepPm % 10U);
    shell_print(line);

    /* Busiest first: pick the largest left each time (n is small). */
    for (UBaseType_t k = 0; k < n; k++) {
        UBaseType_t best = k;
        for (UBaseType_t i = k + 1; i < n; i++) {
            if (diagTasksNow[i].ulRunTimeCounter > diagTasksNow[best].ulRunTimeCounter) {
                best = i;
            }
        }
        diagTasksSwap = diagTasksNow[best];
        diagTasksNow[best] = diagTasksNow[k];
        diagTasksNow[k] = diagTasksSwap;
        TaskStatus_t const *t = &diagTasksNow[k];

        unsigned const pm = wall ? (unsigned)((uint64_t)t->ulRunTimeCounter * 1000U / wall) : 0U;
        snprintf(line, sizeof(line), "  %-16s prio=%lu cpu=%3u.%u%% stack_free=%lu\r\n", t->pcTaskName,
                 (unsigned long)t->uxCurrentPriority, pm / 10U, pm % 10U,
                 (unsigned long)t->usStackHighWaterMark * sizeof(StackType_t));
        shell_print(line);
    }
}
#endif

void diag_dispatch(const char *args) {
    if (strcmp(args, "pipeline") == 0) {
        diag_pipeline();
    } else if (strcmp(args, "rx") == 0) {
        diag_rx();
    } else if (strcmp(args, "mapping") == 0) {
        diag_mapping();
    } else if (strcmp(args, "control") == 0) {
        diag_control();
    } else if (strcmp(args, "frame") == 0) {
        diag_frame();
    } else if (strcmp(args, "wedge") == 0) {
        diag_wedge();
    } else if (strncmp(args, "wedge ", 6) == 0) {
        diag_wedge_one(args + 6);
    } else if (strcmp(args, "telemetry") == 0) {
        diag_telemetry();
    } else if (strcmp(args, "temp") == 0) {
        diag_temp();
    } else if (strcmp(args, "heap") == 0) {
        diag_heap();
#if configGENERATE_RUN_TIME_STATS
    } else if (strcmp(args, "tasks") == 0) {
        diag_tasks();
#endif
#if HELM_HAS_HSE_MEASUREMENT
    } else if (strcmp(args, "clock") == 0) {
        diag_clock();
#endif
#if HELM_HAS_SPORT_UART
    } else if (strcmp(args, "sport") == 0) {
        diag_sport();
#endif
#if HELM_HAS_IMU
    } else if (strcmp(args, "imu") == 0) {
        diag_imu();
#endif
#if HELM_HAS_BARO
    } else if (strcmp(args, "baro") == 0) {
        diag_baro();
#endif
#if HELM_HAS_GPS_UART_TRANSPORT
    } else if (strcmp(args, "gps") == 0) {
        diag_gps();
#endif
#if HELM_FEATURE_ATTITUDE
    } else if (strcmp(args, "attitude") == 0) {
        diag_attitude();
#endif
#if HELM_HAS_BATTERY_SENSE
    } else if (strcmp(args, "battery") == 0) {
        diag_battery();
#endif
#if HELM_HAS_EXT_I2C
    } else if (strcmp(args, "i2c") == 0) {
        diag_i2c();
    } else if (strcmp(args, "mag") == 0) {
        diag_mag();
#endif
#if HELM_HAS_SPI_NAND
    } else if (strcmp(args, "flash") == 0) {
        log_storage_diag(shell_print);
#endif
    } else {
        shell_print("usage: diag <subcommand> -- available: pipeline, rx, mapping, control, frame, wedge, telemetry, temp, heap"
#if configGENERATE_RUN_TIME_STATS
                    ", tasks"
#endif
#if HELM_HAS_SPI_NAND
                    ", flash"
#endif
#if HELM_HAS_HSE_MEASUREMENT
                    ", clock"
#endif
#if HELM_HAS_SPORT_UART
                    ", sport"
#endif
#if HELM_HAS_IMU
                    ", imu"
#endif
#if HELM_HAS_BARO
                    ", baro"
#endif
#if HELM_FEATURE_ATTITUDE
                    ", attitude"
#endif
#if HELM_HAS_BATTERY_SENSE
                    ", battery"
#endif
#if HELM_HAS_GPS_UART_TRANSPORT
                    ", gps"
#endif
#if HELM_HAS_EXT_I2C
                    ", i2c, mag"
#endif
                    "\r\n");
    }
}
