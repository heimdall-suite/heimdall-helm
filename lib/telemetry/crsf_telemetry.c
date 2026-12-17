#include "crsf_telemetry.h"

#include "board_features.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* Text builder without printf: snprintf needs about 750 bytes of stack
   (newlib), more than a minimal task has. Stops at size - 1 and always
   terminates. */
typedef struct {
    char *out;
    size_t size;
    size_t len;
} TextBuf;

static void put_char(TextBuf *b, char c) {
    if (b->len + 1U < b->size) {
        b->out[b->len++] = c;
    }
    b->out[b->len] = '\0';
}

static void put_str(TextBuf *b, char const *s) {
    while (*s != '\0') {
        put_char(b, *s++);
    }
}

static void put_uint(TextBuf *b, unsigned long v) {
    char digits[10];
    int n = 0;
    do {
        digits[n++] = (char)('0' + (int)(v % 10UL));
        v /= 10UL;
    } while (v != 0UL && n < (int)sizeof(digits));
    while (n > 0) {
        put_char(b, digits[--n]);
    }
}

/* Pitch mode and target as one piece of text in CRSF's flight mode frame
   (0x21). EdgeTX shows it as the sensor "FM" without any Lua. The numbers
   are the same as S.Port's 0x5101 (#63): percent of slider travel in OFF,
   degrees in LIMIT and ACTIVE. Text, so the radio can show it but not
   compute with it; a numeric version waits on the custom frame (#19). */
size_t crsf_telemetry_mode_text(float mode, float target, char *out, size_t size) {
    char const *name;
    int const m = (int)mode;
    if (m == 1) {
        name = "LIMIT";
    } else if (m == 2) {
        name = "ACTIVE";
    } else {
        name = "OFF";
    }

    if (size == 0U) {
        return 0;
    }
    TextBuf b = {out, size, 0};
    out[0] = '\0';
    put_str(&b, name);
    put_char(&b, ' ');

    /* Rounded to tenths of a degree, or whole percent. */
    if (m == 1 || m == 2) {
        long tenths = (long)(target * 10.0f + (target < 0.0f ? -0.5f : 0.5f));
        if (tenths < 0) {
            put_char(&b, '-');
            tenths = -tenths;
        }
        put_uint(&b, (unsigned long)tenths / 10UL);
        put_char(&b, '.');
        put_uint(&b, (unsigned long)tenths % 10UL);
    } else {
        float const rounded = target + 0.5f;
        put_uint(&b, rounded > 0.0f ? (unsigned long)rounded : 0UL);
        put_char(&b, '%');
    }
    return b.len;
}

static uint16_t tenths(float v) {
    float const t = v * 10.0f + 0.5f;
    if (t <= 0.0f) {
        return 0;
    }
    return t >= 65535.0f ? 65535U : (uint16_t)t;
}

void crsf_telemetry_battery_payload(float volts, float amps, unsigned char out[CRSF_BATTERY_PAYLOAD_LEN]) {
    uint16_t const v = tenths(volts);
    uint16_t const a = tenths(amps);
    out[0] = (unsigned char)(v >> 8);
    out[1] = (unsigned char)(v & 0xFFU);
    out[2] = (unsigned char)(a >> 8);
    out[3] = (unsigned char)(a & 0xFFU);
    out[4] = 0; /* capacity used, mAh: not counted */
    out[5] = 0;
    out[6] = 0;
    out[7] = 0; /* remaining %: not known */
}

static void put_be32(int32_t v, unsigned char *out) {
    uint32_t const u = (uint32_t)v;
    out[0] = (unsigned char)(u >> 24);
    out[1] = (unsigned char)((u >> 16) & 0xFFU);
    out[2] = (unsigned char)((u >> 8) & 0xFFU);
    out[3] = (unsigned char)(u & 0xFFU);
}

static void put_be16(uint16_t v, unsigned char *out) {
    out[0] = (unsigned char)(v >> 8);
    out[1] = (unsigned char)(v & 0xFFU);
}

/* Rounded to the nearest, clamped to [lo, hi]. */
static int32_t round_clamp(double v, int32_t lo, int32_t hi) {
    if (v <= (double)lo) {
        return lo;
    }
    if (v >= (double)hi) {
        return hi;
    }
    return (int32_t)(v + (v < 0.0 ? -0.5 : 0.5));
}

void crsf_telemetry_gps_payload(float lat_deg, float lon_deg, float speed_mps, float course_deg, float alt_m,
                                uint8_t satellites, unsigned char out[CRSF_GPS_PAYLOAD_LEN]) {
    put_be32(round_clamp((double)lat_deg * 1e7, -900000000, 900000000), &out[0]);
    put_be32(round_clamp((double)lon_deg * 1e7, -1800000000, 1800000000), &out[4]);
    put_be16((uint16_t)round_clamp((double)speed_mps * 36.0, 0, 65535), &out[8]); /* m/s -> km/h x 10 */
    put_be16((uint16_t)round_clamp((double)course_deg * 100.0, 0, 35999), &out[10]);
    put_be16((uint16_t)round_clamp((double)alt_m + 1000.0, 0, 65535), &out[12]);
    out[14] = satellites;
}

static void put_rad10000(float deg, unsigned char *out) {
    float const r = deg * (0.017453293f * 10000.0f);
    float const rounded = r + (r < 0.0f ? -0.5f : 0.5f);
    int32_t v = (int32_t)rounded;
    if (v > 32767) {
        v = 32767;
    } else if (v < -32768) {
        v = -32768;
    }
    uint16_t const u = (uint16_t)(int16_t)v;
    out[0] = (unsigned char)(u >> 8);
    out[1] = (unsigned char)(u & 0xFFU);
}

void crsf_telemetry_attitude_payload(float pitch_deg, float roll_deg, unsigned char out[CRSF_ATTITUDE_PAYLOAD_LEN]) {
    put_rad10000(pitch_deg, &out[0]);
    put_rad10000(roll_deg, &out[2]);
    out[4] = 0; /* yaw */
    out[5] = 0;
}

size_t crsf_telemetry_values_payload(uint16_t const ids[], int32_t const values[], size_t count, unsigned char *out,
                                     size_t size) {
    if (size < 3U) {
        return 0;
    }
    out[0] = 0xEAU; /* the radio */
    out[1] = 0xC8U; /* Helm, as a flight controller */
    out[2] = CRSF_HELM_VALUES_VERSION;
    size_t n = 3U;
    for (size_t i = 0; i < count && n + CRSF_HELM_VALUE_BYTES <= size; i++) {
        uint32_t const v = (uint32_t)values[i];
        out[n++] = (unsigned char)(ids[i] & 0xFFU);
        out[n++] = (unsigned char)(ids[i] >> 8);
        out[n++] = (unsigned char)(v & 0xFFU);
        out[n++] = (unsigned char)((v >> 8) & 0xFFU);
        out[n++] = (unsigned char)((v >> 16) & 0xFFU);
        out[n++] = (unsigned char)(v >> 24);
    }
    return n;
}

/* Radio config reply chunks sent (#76), for `diag rx`. Written by the
   sending task only; stays 0 without it. */
static uint32_t cfgChunksOut;

uint32_t crsf_telemetry_cfg_chunks_out(void) {
    return cfgChunksOut;
}

#if HELM_FEATURE_TELEMETRY_CRSF && HELM_HAS_CRSF_TX

#include "FreeRTOS.h"
#include "task.h"
#include "task_priorities.h"
#include "rx.h"
#include "telemetry.h"
#if HELM_FEATURE_RADIO_CFG
#include "radio_cfg.h"
#endif

#define CRSF_TYPE_GPS 0x02U
#define CRSF_TYPE_BATTERY 0x08U
#define CRSF_TYPE_ATTITUDE 0x1EU
#define CRSF_TYPE_FLIGHT_MODE 0x21U
#define CRSF_TYPE_HELM_VALUES 0x7EU

/* Helm's own values once a second: every 20th slot. */
#define CRSF_HELM_VALUES_EVERY 20U

/* One frame every 50 ms, in the order attitude, flight mode, attitude,
   then GPS or battery: attitude ten times a second, flight mode five, GPS
   four and battery once (ground speed matters more than a voltage that
   changes slowly). Without a fix, battery takes GPS's turns. One at a time,
   so the receiver's buffer can't overflow. ELRS sends on whatever the
   radio's Telem Ratio lets through (1:8 recommended, .docs/hardware.md). */
#define CRSF_TELEMETRY_PERIOD_MS 50
/* Of every CRSF_BATTERY_EVERY turns of the GPS/battery slot, one is the
   battery's. */
#define CRSF_BATTERY_EVERY 5U

/* "ACTIVE -100.0" is 13 characters; room to spare. */
#define CRSF_MODE_TEXT_MAX 16U

static void send_flight_mode(void) {
    TelemetryEntry mode;
    TelemetryEntry target;
    telemetry_get(TELEM_FIELD_PITCH_MODE, &mode);
    telemetry_get(TELEM_FIELD_PITCH_TARGET, &target);
    if (mode.status != TELEM_STATUS_OK || target.status != TELEM_STATUS_OK) {
        return;
    }
    char text[CRSF_MODE_TEXT_MAX];
    size_t const len = crsf_telemetry_mode_text(mode.value, target.value, text, sizeof(text));
    /* The zero goes along: the frame's text is zero-terminated. */
    (void)rx_crsf_send_frame(CRSF_TYPE_FLIGHT_MODE, (uint8_t const *)text, (uint8_t)(len + 1U));
}

/* Only when the board measures a voltage: no frame beats a made-up 0 V.
   Current is 0 without a sensor (TELEM_STATUS_FAILED). */
static void send_battery(void) {
    TelemetryEntry volts;
    TelemetryEntry amps;
    telemetry_get(TELEM_FIELD_BATTERY_VOLTAGE, &volts);
    telemetry_get(TELEM_FIELD_BATTERY_CURRENT, &amps);
    if (volts.status != TELEM_STATUS_OK) {
        return;
    }
    unsigned char payload[CRSF_BATTERY_PAYLOAD_LEN];
    crsf_telemetry_battery_payload(volts.value, amps.status == TELEM_STATUS_OK ? amps.value : 0.0f, payload);
    (void)rx_crsf_send_frame(CRSF_TYPE_BATTERY, payload, (uint8_t)sizeof(payload));
}

/* Only with a fix: no frame beats a made-up position. False without one. */
static bool send_gps(void) {
    TelemetryEntry lat;
    TelemetryEntry lon;
    TelemetryEntry speed;
    TelemetryEntry course;
    TelemetryEntry alt;
    TelemetryEntry sats;
    telemetry_get(TELEM_FIELD_GPS_LATITUDE, &lat);
    telemetry_get(TELEM_FIELD_GPS_LONGITUDE, &lon);
    telemetry_get(TELEM_FIELD_GPS_SPEED, &speed);
    telemetry_get(TELEM_FIELD_GPS_COURSE, &course);
    telemetry_get(TELEM_FIELD_GPS_ALTITUDE, &alt);
    telemetry_get(TELEM_FIELD_GPS_SATELLITES, &sats);
    if (lat.status != TELEM_STATUS_OK || lon.status != TELEM_STATUS_OK) {
        return false;
    }
    unsigned char payload[CRSF_GPS_PAYLOAD_LEN];
    crsf_telemetry_gps_payload(lat.value, lon.value, speed.value, course.value, alt.value,
                               (uint8_t)(sats.value > 255.0f ? 255U : (unsigned)sats.value), payload);
    (void)rx_crsf_send_frame(CRSF_TYPE_GPS, payload, (uint8_t)sizeof(payload));
    return true;
}

/* Only while the estimator has settled values (#49). */
static void send_attitude(void) {
    TelemetryEntry pitch;
    TelemetryEntry roll;
    telemetry_get(TELEM_FIELD_ATTITUDE_PITCH, &pitch);
    telemetry_get(TELEM_FIELD_ATTITUDE_ROLL, &roll);
    if (pitch.status != TELEM_STATUS_OK || roll.status != TELEM_STATUS_OK) {
        return;
    }
    unsigned char payload[CRSF_ATTITUDE_PAYLOAD_LEN];
    crsf_telemetry_attitude_payload(pitch.value, roll.value, payload);
    (void)rx_crsf_send_frame(CRSF_TYPE_ATTITUDE, payload, (uint8_t)sizeof(payload));
}

/* Helm's own values (crsf_telemetry.h), those the table has. False if
   none, so the slot goes to the rotation. The IDs are sport.c's. Not
   inlined: the task's own frame stays under the CI limit (#182). */
__attribute__((noinline)) static bool send_helm_values(void) {
    static struct {
        TelemetryField field;
        uint16_t id;
        float scale; /* the S.Port encoding's: 100 for centidegrees */
    } const kValues[] = {
        {TELEM_FIELD_LOG_FLASH_USED, 0x5105U, 1.0f},
        {TELEM_FIELD_LOG_STATE, 0x5108U, 1.0f},
#if HELM_HAS_EXT_I2C
        {TELEM_FIELD_MAG_HEADING, 0x5107U, 100.0f}, /* the compass heading (#182) */
#endif
    };
    /* Off the stack, as the payload. Only this task calls it. */
    static uint16_t ids[sizeof(kValues) / sizeof(kValues[0])];
    static int32_t values[sizeof(kValues) / sizeof(kValues[0])];
    size_t count = 0;
    for (size_t i = 0; i < sizeof(kValues) / sizeof(kValues[0]); i++) {
        TelemetryEntry e;
        telemetry_get(kValues[i].field, &e);
        if (e.status == TELEM_STATUS_OK) {
            ids[count] = kValues[i].id;
            float const v = e.value * kValues[i].scale;
            values[count] = (int32_t)(v + (v < 0.0f ? -0.5f : 0.5f));
            count++;
        }
    }
    if (count == 0U) {
        return false;
    }
    static unsigned char payload[3U + sizeof(kValues) / sizeof(kValues[0]) * CRSF_HELM_VALUE_BYTES];
    size_t const len = crsf_telemetry_values_payload(ids, values, count, payload, sizeof(payload));
    (void)rx_crsf_send_frame(CRSF_TYPE_HELM_VALUES, payload, (uint8_t)len);
    return true;
}

#if HELM_FEATURE_RADIO_CFG
/* A reply chunk of the radio config protocol (#76), if one is waiting:
   extended frame 0x7B, from Helm (0xC8) to the radio (0xEA). */
#define CRSF_TYPE_RADIO_CFG_REPLY 0x7BU
#define CRSF_ADDR_RADIO 0xEAU
#define CRSF_ADDR_FLIGHT_CONTROLLER 0xC8U

static bool send_radio_cfg_reply(void) {
    uint8_t payload[2U + 58U];
    uint8_t const n = radio_cfg_take_chunk(&radio_cfg_link_crsf, &payload[2]);
    if (n == 0U) {
        return false;
    }
    payload[0] = CRSF_ADDR_RADIO;
    payload[1] = CRSF_ADDR_FLIGHT_CONTROLLER;
    if (rx_crsf_send_frame(CRSF_TYPE_RADIO_CFG_REPLY, payload, (uint8_t)(n + 2U))) {
        cfgChunksOut++;
    }
    return true;
}
#endif

static void crsf_telemetry_task(void *arg) {
    (void)arg;
    uint8_t slot = 0;
    uint8_t untilBattery = 0;
    uint8_t untilValues = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(CRSF_TELEMETRY_PERIOD_MS));
#if HELM_FEATURE_RADIO_CFG
        /* A reply takes the slot: the radio is waiting for it, and the
           telemetry rotation picks up where it was afterwards. */
        if (send_radio_cfg_reply()) {
            continue;
        }
#endif
        if (++untilValues >= CRSF_HELM_VALUES_EVERY) {
            untilValues = 0;
            if (send_helm_values()) {
                continue;
            }
        }
        switch (slot) {
        case 1:
            send_flight_mode();
            break;
        case 3:
            if (++untilBattery >= CRSF_BATTERY_EVERY) {
                untilBattery = 0;
                send_battery();
            } else if (!send_gps()) {
                send_battery();
            }
            break;
        default:
            send_attitude();
            break;
        }
        slot = (uint8_t)((slot + 1U) % 4U);
    }
}

void crsf_telemetry_start(void) {
    /* Twice the minimum: a radio config reply puts a 60-byte frame on the
       stack (#76); with the minimum, 108 bytes were left on nexus_xr. */
    xTaskCreate(crsf_telemetry_task, "crsf_tlm", configMINIMAL_STACK_SIZE * 2, NULL, TASK_PRIO_SENSORS, NULL);
}

#endif /* HELM_FEATURE_TELEMETRY_CRSF && HELM_HAS_CRSF_TX */
