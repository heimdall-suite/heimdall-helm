/* PC tests for lib/telemetry/crsf_telemetry.c (#19): the flight mode
   text the radio shows as "FM". */
#include "crsf_telemetry.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "fake_radio_cfg.h"
#include "fake_rtos.h"
#include "rx.h"
#include "telemetry.h"

static int failures;

/* The sending task links against these; only the text is tested here. */
void telemetry_get(TelemetryField field, TelemetryEntry *out) {
    (void)field;
    memset(out, 0, sizeof(*out));
}

/* The last frame the task sent. */
static uint8_t sentType;
static uint8_t sent[64];
static uint8_t sentLen;

bool rx_crsf_send_frame(uint8_t type, uint8_t const *payload, uint8_t payloadLen) {
    sentType = type;
    sentLen = payloadLen;
    memcpy(sent, payload, payloadLen);
    return true;
}

/* A radio config reply chunk (#76) takes the task's next slot, as an
   extended frame 0x7B from Helm (0xC8) to the radio (0xEA). */
static void test_radio_cfg_reply(void) {
    crsf_telemetry_start();
    TaskFunction_t const task = fake_last_task;
    fake_cfg_stage_reply(&radio_cfg_link_crsf, (uint8_t const[]){0x80, 0x01, 0x81, 0x07, 0x01, 0x00}, 6);
    fake_run_task(task, 1);
    bool const ok = sentType == 0x7B && sentLen == 8 &&
                    memcmp(sent, (uint8_t const[]){0xEA, 0xC8, 0x80, 0x01, 0x81, 0x07, 0x01, 0x00}, 8) == 0 &&
                    crsf_telemetry_cfg_chunks_out() == 1U;
    printf("%s reply chunk: 0x7B, EA C8 then the chunk, counted\n", ok ? "  ok  " : " FAIL ");
    failures += ok ? 0 : 1;

    sentType = 0;
    fake_cfg_stage_reply(&radio_cfg_link_sport, (uint8_t const[]){0x80, 0x01}, 2);
    fake_run_task(task, 1);
    bool const ok2 = sentType != 0x7B;
    printf("%s S.Port's reply: not sent here, telemetry as usual\n", ok2 ? "  ok  " : " FAIL ");
    failures += ok2 ? 0 : 1;
}

static void check_text(char const *what, float mode, float target, char const *want) {
    char out[16];
    size_t const len = crsf_telemetry_mode_text(mode, target, out, sizeof(out));
    bool const ok = strcmp(out, want) == 0 && len == strlen(want);
    printf("%s %s: \"%s\" (want \"%s\")\n", ok ? "  ok  " : " FAIL ", what, out, want);
    failures += ok ? 0 : 1;
}

/* Helm's own values frame (0x7E): addresses, version, then id + i32 per
   value, little-endian; what doesn't fit is left out. */
static void test_values_payload(void) {
    uint16_t const ids[] = {0x5105U, 0x5108U};
    int32_t const values[] = {42, -2};
    unsigned char p[32];
    size_t const n = crsf_telemetry_values_payload(ids, values, 2U, p, sizeof(p));
    unsigned char const want[] = {0xEA, 0xC8, 1, 0x05, 0x51, 42, 0, 0, 0, 0x08, 0x51, 0xFE, 0xFF, 0xFF, 0xFF};
    bool const ok = n == sizeof(want) && memcmp(p, want, sizeof(want)) == 0;
    printf("%s: values payload\n", ok ? "PASS" : "FAIL");
    failures += ok ? 0 : 1;

    size_t const cut = crsf_telemetry_values_payload(ids, values, 2U, p, 3U + CRSF_HELM_VALUE_BYTES + 5U);
    bool const okCut = cut == 3U + CRSF_HELM_VALUE_BYTES;
    printf("%s: values payload leaves out what doesn't fit\n", okCut ? "PASS" : "FAIL");
    failures += okCut ? 0 : 1;
}

int main(void) {
    test_values_payload();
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

    {
        /* 45.12345 N, 122.5 W: 451234500 and -1225000000; 10 m/s = 360 km/h x 10 = 0x0168; 270.5 deg = 27050 =
           0x69AA; 63 m -> 1063 = 0x0427; 7 satellites. */
        unsigned char p[CRSF_GPS_PAYLOAD_LEN];
        crsf_telemetry_gps_payload(45.12345f, -122.5f, 10.0f, 270.5f, 63.0f, 7U, p);
        int32_t const lat = (int32_t)((uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]);
        int32_t const lon = (int32_t)((uint32_t)p[4] << 24 | (uint32_t)p[5] << 16 | (uint32_t)p[6] << 8 | p[7]);
        /* A float holds 45 degrees to about 4e-6, so allow 40 units. */
        bool const ok = lat > 451234500 - 40 && lat < 451234500 + 40 && lon > -1225000000 - 40 &&
                        lon < -1225000000 + 40 && p[8] == 0x01 && p[9] == 0x68 && p[10] == 0x69 && p[11] == 0xAA &&
                        p[12] == 0x04 && p[13] == 0x27 && p[14] == 7;
        printf("%s gps: lat/lon x 1e7, km/h x 10, course x 100, alt + 1000, sats\n", ok ? "  ok  " : " FAIL ");
        failures += ok ? 0 : 1;

        crsf_telemetry_gps_payload(0.0f, 0.0f, -1.0f, 360.0f, -2000.0f, 0U, p);
        bool const ok2 = p[8] == 0 && p[9] == 0 && p[10] == 0x8C && p[11] == 0x9F && p[12] == 0 && p[13] == 0;
        printf("%s gps: negative speed 0, course 360 -> 359.99, altitude below -1000 m -> 0\n",
               ok2 ? "  ok  " : " FAIL ");
        failures += ok2 ? 0 : 1;
    }

    char small[6];
    size_t const len = crsf_telemetry_mode_text(1.0f, 7.0f, small, sizeof(small));
    bool const ok = len == 5 && strcmp(small, "LIMIT") == 0;
    printf("%s too small a buffer: cut, still terminated: \"%s\"\n", ok ? "  ok  " : " FAIL ", small);
    failures += ok ? 0 : 1;

    test_radio_cfg_reply();
    printf("%s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
