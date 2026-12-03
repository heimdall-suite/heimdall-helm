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

#if HELM_FEATURE_TELEMETRY_CRSF && HELM_HAS_CRSF_TX

#include "FreeRTOS.h"
#include "task.h"
#include "task_priorities.h"
#include "rx.h"
#include "telemetry.h"

#define CRSF_TYPE_BATTERY 0x08U
#define CRSF_TYPE_FLIGHT_MODE 0x21U

/* One frame every 100 ms, taking turns, so each goes five times a second:
   enough for values a person reads, and one at a time so the receiver's
   buffer can't overflow. */
#define CRSF_TELEMETRY_PERIOD_MS 100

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

static void crsf_telemetry_task(void *arg) {
    (void)arg;
    bool batteryTurn = false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(CRSF_TELEMETRY_PERIOD_MS));
        if (batteryTurn) {
            send_battery();
        } else {
            send_flight_mode();
        }
        batteryTurn = !batteryTurn;
    }
}

void crsf_telemetry_start(void) {
    xTaskCreate(crsf_telemetry_task, "crsf_tlm", configMINIMAL_STACK_SIZE, NULL, TASK_PRIO_SENSORS, NULL);
}

#endif /* HELM_FEATURE_TELEMETRY_CRSF && HELM_HAS_CRSF_TX */
