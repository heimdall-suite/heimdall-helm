/* PC tests for lib/telemetry/crsf_telemetry.c (#19): the flight mode
   text the radio shows as "FM". */
#include "crsf_telemetry.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "rx.h"
#include "telemetry.h"

static int failures;

/* The sending task links against these; only the text is tested here. */
void telemetry_get(TelemetryField field, TelemetryEntry *out) {
    (void)field;
    memset(out, 0, sizeof(*out));
}

bool rx_crsf_send_frame(uint8_t type, uint8_t const *payload, uint8_t payloadLen) {
    (void)type;
    (void)payload;
    (void)payloadLen;
    return true;
}

static void check_text(char const *what, float mode, float target, char const *want) {
    char out[16];
    size_t const len = crsf_telemetry_mode_text(mode, target, out, sizeof(out));
    bool const ok = strcmp(out, want) == 0 && len == strlen(want);
    printf("%s %s: \"%s\" (want \"%s\")\n", ok ? "  ok  " : " FAIL ", what, out, want);
    failures += ok ? 0 : 1;
}

int main(void) {
    check_text("OFF, slider 45 %", 0.0f, 45.0f, "OFF 45%");
    check_text("OFF, rounds to whole percent", 0.0f, 44.6f, "OFF 45%");
    check_text("OFF, slider at 0", 0.0f, 0.0f, "OFF 0%");
    check_text("OFF, slider at 100", 0.0f, 100.0f, "OFF 100%");
    check_text("LIMIT 7 degrees", 1.0f, 7.0f, "LIMIT 7.0");
    check_text("LIMIT rounds to tenths", 1.0f, 7.04f, "LIMIT 7.0");
    check_text("LIMIT rounds up", 1.0f, 7.06f, "LIMIT 7.1");
    check_text("LIMIT 15 degrees", 1.0f, 15.0f, "LIMIT 15.0");
    check_text("ACTIVE 0.5", 2.0f, 0.5f, "ACTIVE 0.5");
    check_text("ACTIVE negative", 2.0f, -1.25f, "ACTIVE -1.3");
    check_text("unknown mode reads as OFF", 7.0f, 10.0f, "OFF 10%");

    {
        unsigned char p[CRSF_BATTERY_PAYLOAD_LEN];
        crsf_telemetry_battery_payload(7.84f, 12.36f, p);
        bool const ok = p[0] == 0x00 && p[1] == 78 && p[2] == 0x00 && p[3] == 124 && p[4] == 0 && p[5] == 0 &&
                        p[6] == 0 && p[7] == 0;
        printf("%s battery 7.84 V, 12.36 A: 78, 124 tenths, big-endian, rest 0\n", ok ? "  ok  " : " FAIL ");
        failures += ok ? 0 : 1;

        crsf_telemetry_battery_payload(70.0f, 0.0f, p);
        bool const ok2 = p[0] == 0x02 && p[1] == 0xBC && p[2] == 0 && p[3] == 0; /* 700 = 0x02BC */
        printf("%s battery 70.0 V: 700 = 0x02BC\n", ok2 ? "  ok  " : " FAIL ");
        failures += ok2 ? 0 : 1;

        crsf_telemetry_battery_payload(-0.3f, -1.0f, p);
        bool const ok3 = p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 0;
        printf("%s negative values send 0\n", ok3 ? "  ok  " : " FAIL ");
        failures += ok3 ? 0 : 1;
    }

    {
        /* 10 deg = 0.17453 rad -> 1745 = 0x06D1; -5 deg -> -873 = 0xFC97. */
        unsigned char p[CRSF_ATTITUDE_PAYLOAD_LEN];
        crsf_telemetry_attitude_payload(10.0f, -5.0f, p);
        bool const ok = p[0] == 0x06 && p[1] == 0xD1 && p[2] == 0xFC && p[3] == 0x97 && p[4] == 0 && p[5] == 0;
        printf("%s attitude 10 / -5 deg: 1745, -873 in rad x 10000, yaw 0\n", ok ? "  ok  " : " FAIL ");
        failures += ok ? 0 : 1;

        crsf_telemetry_attitude_payload(180.0f, -180.0f, p);
        bool const ok2 = p[0] == 0x7A && p[1] == 0xB8 && p[2] == 0x85 && p[3] == 0x48; /* +-31416 */
        printf("%s attitude +-180 deg: +-31416\n", ok2 ? "  ok  " : " FAIL ");
        failures += ok2 ? 0 : 1;
    }

    char small[6];
    size_t const len = crsf_telemetry_mode_text(1.0f, 7.0f, small, sizeof(small));
    bool const ok = len == 5 && strcmp(small, "LIMIT") == 0;
    printf("%s too small a buffer: cut, still terminated: \"%s\"\n", ok ? "  ok  " : " FAIL ", small);
    failures += ok ? 0 : 1;

    printf("%s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
