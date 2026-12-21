/* PC tests for lib/telemetry/sport.c (#107): data frames (stuffing and
   checksum), value encodings, poll detection, radio config chunks both
   ways (#76), and the task answering polls in turn. The expected bytes are
   worked out by hand, not by the same code. sport.c is included whole,
   with the real settings store over a RAM flash. */
#include "sport.c"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fake_radio_cfg.h"
#include "fake_rtos.h"

static int failures;

static void check_eq(char const *what, long got, long want) {
    bool const ok = got == want;
    printf("%s %s: %ld (want %ld)\n", ok ? "  ok  " : " FAIL ", what, got, want);
    failures += ok ? 0 : 1;
}

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

static void check_bytes(char const *what, uint8_t const *got, uint8_t gotLen, uint8_t const *want,
                        uint8_t wantLen) {
    bool const ok = gotLen == wantLen && memcmp(got, want, wantLen) == 0;
    printf("%s %s:", ok ? "  ok  " : " FAIL ", what);
    for (uint8_t i = 0; i < gotLen; i++) {
        printf(" %02X", got[i]);
    }
    printf("\n");
    failures += ok ? 0 : 1;
}

/* ---- Telemetry the task reads ---- */

static TelemetryEntry telem[TELEM_FIELD_COUNT];

void telemetry_get(TelemetryField field, TelemetryEntry *out) {
    *out = telem[field];
}

static void telem_set(TelemetryField field, float value, TelemetryStatus status) {
    telem[field].value = value;
    telem[field].status = status;
}

/* ---- The board's half-duplex UART ---- */

static uint8_t rxBytes[64];
static int rxLen;
static int rxPos;
static uint8_t txBytes[256];
static int txLen;
static int writes;

void board_sport_uart_set_rx_task(TaskHandle_t task) {
    (void)task;
}

static int sportPort = -1;

bool board_sport_uart_init(uint8_t portIndex) {
    sportPort = portIndex;
    return true;
}

bool board_sport_uart_available(void) {
    return rxPos < rxLen;
}

uint8_t board_sport_uart_read_byte(void) {
    return rxBytes[rxPos++];
}

void board_sport_uart_write(const uint8_t *data, uint8_t length) {
    memcpy(&txBytes[txLen], data, length);
    txLen += length;
    writes++;
}

static void receive(uint8_t const *bytes, int len) {
    memcpy(rxBytes, bytes, (size_t)len);
    rxLen = len;
    rxPos = 0;
    txLen = 0;
    writes = 0;
}

static void feed(uint8_t const *bytes, int len) {
    for (int i = 0; i < len; i++) {
        sport_receive_byte(bytes[i]);
    }
}

/* ---- Frames ---- */

static void test_frames(void) {
    uint8_t f[SPORT_MAX_STUFFED_BYTES];
    uint8_t n;

    /* 10 00 51 01 00 00 00: sum 0x62, checksum 0xFF - 0x62 = 0x9D. */
    n = sport_build_data_frame(f, 0x5100, 1);
    check_bytes("heartbeat 1", f, n, (uint8_t const[]){0x10, 0x00, 0x51, 0x01, 0x00, 0x00, 0x00, 0x9D}, 8);

    /* 0x7D and 0x7E in the value are stuffed (7D 5D, 7D 5E); the sum uses
       them unstuffed: 0x10+0x10+0x02+0x7D+0x7E = 0x11D, folded 0x1E,
       checksum 0xE1. */
    n = sport_build_data_frame(f, 0x0210, 0x7E7D);
    check_bytes("stuffed value, folded sum", f, n,
                (uint8_t const[]){0x10, 0x10, 0x02, 0x7D, 0x5D, 0x7D, 0x5E, 0x00, 0x00, 0xE1}, 10);

    /* Sum 0x10+0x51+0x20 = 0x81, so the checksum is 0x7E: stuffed too. */
    n = sport_build_data_frame(f, 0x5100, 0x20);
    check_bytes("checksum byte stuffed", f, n,
                (uint8_t const[]){0x10, 0x00, 0x51, 0x20, 0x00, 0x00, 0x00, 0x7D, 0x5E}, 9);

    /* Every byte reserved: the longest frame must fit the buffer. */
    n = sport_build_data_frame(f, 0x7E7D, 0x7E7D7E7D);
    check("worst case fits SPORT_MAX_STUFFED_BYTES", n <= SPORT_MAX_STUFFED_BYTES);
}

static void test_encoding(void) {
    check_eq("voltage 12.34 V -> 1234", sport_encode_value(SPORT_ENCODE_CENTIVOLTS, 12.34f), 1234);
    check_eq("current 5.5 A -> 55", sport_encode_value(SPORT_ENCODE_DECIAMPS, 5.5f), 55);
    check_eq("altitude 12.5 m -> 1250 cm", sport_encode_value(SPORT_ENCODE_ALT_CM, 12.5f), 1250);
    check_eq("speed 10 m/s -> 19438 knots/1000", sport_encode_value(SPORT_ENCODE_SPEED_KNOTS_X1000, 10.0f), 19438);

    /* LATLONG: minutes * 10000, bit 31 longitude, bit 30 south/west.
       55.605 deg = 3336.3 minutes -> 33363000. */
    uint32_t const lat = (uint32_t)sport_encode_value(SPORT_ENCODE_GPS_LAT, 55.605f);
    check("latitude 55.605 N: 33363000 (+-3), no flag bits",
          (lat & 0xC0000000U) == 0U && labs((long)lat - 33363000L) <= 3);
    uint32_t const lon = (uint32_t)sport_encode_value(SPORT_ENCODE_GPS_LON, -13.0f);
    check("longitude 13 W: 7800000 (+-3), bits 31 and 30",
          (lon & 0xC0000000U) == 0xC0000000U && labs((long)(lon & 0x3FFFFFFFU) - 7800000L) <= 3);

    /* 0x5101: mode in the high half, target * 100 as int16 in the low (#63). */
    telem_set(TELEM_FIELD_PITCH_TARGET, 7.0f, TELEM_STATUS_OK);
    check_eq("LIMIT, 7 deg -> 0x000102BC", sport_encode_value(SPORT_ENCODE_AOA_MODE_TARGET, 1.0f), 0x000102BC);
    telem_set(TELEM_FIELD_PITCH_TARGET, -5.5f, TELEM_STATUS_OK);
    check_eq("ACTIVE, -5.5 deg -> 0x0002FDDA", sport_encode_value(SPORT_ENCODE_AOA_MODE_TARGET, 2.0f), 0x0002FDDA);

    /* 0x0850, as EdgeTX decodes it: date yy|mm|dd|FF, time hh|mm|ss|00. */
    check_eq("date 1994-03-23 -> 0x5E0317FF", sport_encode_value(SPORT_ENCODE_GPS_DATE, 940323.0f), 0x5E0317FF);
    check_eq("date 2026-12-02 -> 0x1A0C02FF", sport_encode_value(SPORT_ENCODE_GPS_DATE, 261202.0f), 0x1A0C02FF);
    check_eq("time 12:35:19 -> 0x0C231300", sport_encode_value(SPORT_ENCODE_GPS_TIME, 123519.0f), 0x0C231300);
    check_eq("time 23:59:59 -> 0x173B3B00", sport_encode_value(SPORT_ENCODE_GPS_TIME, 235959.0f), 0x173B3B00);
    check_eq("time 00:00:00 -> 0, low byte 0 = a time", sport_encode_value(SPORT_ENCODE_GPS_TIME, 0.0f), 0);

    /* 0x5107, the compass heading (#182): AoA's plain centidegrees. */
    check_eq("heading 123.45 deg -> 12345", sport_encode_value(SPORT_ENCODE_CENTIDEGREES, 123.45f), 12345);
    check_eq("heading 359.99 deg -> 35999", sport_encode_value(SPORT_ENCODE_CENTIDEGREES, 359.99f), 35999);
    int headingAt = -1;
    for (int i = 0; i < (int)SPORT_FIELD_COUNT; i++) {
        headingAt = sport_fields[i].field == TELEM_FIELD_MAG_HEADING ? i : headingAt;
    }
    check("heading on 0x5107, in centidegrees", headingAt >= 0 && sport_fields[headingAt].dataId == 0x5107 &&
                                                    sport_fields[headingAt].encode == SPORT_ENCODE_CENTIDEGREES);

    /* EdgeTX sets its clock on the time, with the date it has: date first. */
    int dateAt = -1, timeAt = -1;
    for (int i = 0; i < (int)SPORT_FIELD_COUNT; i++) {
        dateAt = sport_fields[i].field == TELEM_FIELD_GPS_DATE ? i : dateAt;
        timeAt = sport_fields[i].field == TELEM_FIELD_GPS_TIME ? i : timeAt;
    }
    check("date sent right before time, both on 0x0850",
          dateAt >= 0 && timeAt == dateAt + 1 && sport_fields[dateAt].dataId == 0x0850 &&
              sport_fields[timeAt].dataId == 0x0850);
}

/* ---- Receiving ---- */

static void test_polls(void) {
    uint32_t markers0, matches0, markers, matches;
    sport_get_counters(&markers0, &matches0);
    check("7E 1B is Helm's poll", !sport_receive_byte(0x7E) && sport_receive_byte(0x1B));
    check("7E 22 is someone else's", !sport_receive_byte(0x7E) && !sport_receive_byte(0x22));
    check("1B without 7E before it is not a poll", !sport_receive_byte(0x1B));
    sport_get_counters(&markers, &matches);
    check_eq("poll markers counted", markers - markers0, 2);
    check_eq("polls for Helm counted", matches - matches0, 1);
}

/* Radio config requests (#76): a push on 0x0D with frame ID 0x60, its 6
   data bytes the chunk. */
static void test_cfg_requests(void) {
    uint32_t in0, out0, in, out;
    sport_get_cfg_counters(&in0, &out0);

    /* 60 | 80 01 01 07 00 00: first chunk, Info, request id 7. Sum
       0x60+0x80+0x01+0x01+0x07 = 0xE9, checksum 0x16. */
    fake_cfg_queued_count = 0;
    feed((uint8_t const[]){0x7E, 0x0D, 0x60, 0x80, 0x01, 0x01, 0x07, 0x00, 0x00, 0x16}, 10);
    sport_get_cfg_counters(&in, &out);
    check("request push: queued as one 6-byte chunk on the S.Port link",
          fake_cfg_queued_count == 1 && fake_cfg_queued_link == &radio_cfg_link_sport && fake_cfg_queued_len == 6 &&
              memcmp(fake_cfg_queued, (uint8_t const[]){0x80, 0x01, 0x01, 0x07, 0x00, 0x00}, 6) == 0 &&
              in == in0 + 1);

    /* Wrong checksum: dropped. */
    feed((uint8_t const[]){0x7E, 0x0D, 0x60, 0x80, 0x01, 0x01, 0x07, 0x00, 0x00, 0x17}, 10);
    check_eq("bad checksum: not queued", fake_cfg_queued_count, 1);

    /* The retired trim push (0x50, #42), valid checksum: ignored, and
       out1.center keeps its default. Sum 0xAA, checksum 0x55. */
    uint32_t v = 0;
    feed((uint8_t const[]){0x7E, 0x0D, 0x50, 0x14, 0x00, 0x40, 0x06, 0x00, 0x00, 0x55}, 10);
    param_get_u32(param_output_slot_id(1, PARAM_OUTPUT_FIELD_CENTER), &v);
    check("old trim push 0x50: ignored", fake_cfg_queued_count == 1 && v == 1500U);

    /* A 7E in the chunk arrives stuffed as 7D 5E. Sum 0x60+0x80+0x01+0x04
       +0x7E+0x06 = 0x169, folded 0x6A, checksum 0x95. */
    feed((uint8_t const[]){0x7E, 0x0D, 0x60, 0x80, 0x01, 0x04, 0x7D, 0x5E, 0x06, 0x00, 0x95}, 11);
    check("stuffed request: unstuffed in the queue",
          fake_cfg_queued_count == 2 && memcmp(fake_cfg_queued, (uint8_t const[]){0x80, 0x01, 0x04, 0x7E, 0x06, 0x00}, 6) == 0);

    /* A poll right after a push is still seen. */
    check("poll after a push", !sport_receive_byte(0x7E) && sport_receive_byte(0x1B));
}

/* ---- The task: one answer per poll, in turn ---- */

static uint16_t answered_id(void) {
    return (uint16_t)(txBytes[1] | (txBytes[2] << 8));
}

static void test_task(void) {
    /* #103: nothing starts while telemetry.source is none (the test
       board's default). */
    fake_last_task = NULL;
    sport_start();
    check("telemetry.source none: no task, UART untouched", fake_last_task == NULL && sportPort == -1);
    check("telemetry.port B", param_set_port(PARAM_TELEMETRY_PORT, 1U, PARAM_PORT_TRANSPORT_UART) == PARAM_OK);
    check("telemetry.source direct",
          param_set_checked(PARAM_TELEMETRY_SOURCE, PARAM_PORT_SOURCE_DIRECT) == PARAM_OK);

    sport_start();
    check("then: task, UART on port B", fake_last_task != NULL && sportPort == 1);
    TaskFunction_t const task = fake_last_task;
    for (int i = 0; i < TELEM_FIELD_COUNT; i++) {
        telem_set((TelemetryField)i, 0.0f, TELEM_STATUS_FAILED);
    }
    uint8_t const poll[] = {0x7E, 0x1B};

    receive(poll, 2);
    fake_run_task(task, 1);
    check_eq("nothing valid: silent", writes, 0);

    telem_set(TELEM_FIELD_TEST, 42.0f, TELEM_STATUS_OK);
    telem_set(TELEM_FIELD_GPS_SATELLITES, 6.0f, TELEM_STATUS_OK);
    sportFieldIndex = 0;
    receive(poll, 2);
    fake_run_task(task, 1);
    check("first poll: heartbeat 0x5100 = 42", writes == 1 && answered_id() == 0x5100 && txBytes[3] == 42);
    receive(poll, 2);
    fake_run_task(task, 1);
    check("second poll: skips FAILED fields to satellites 0x0410 = 6",
          writes == 1 && answered_id() == 0x0410 && txBytes[3] == 6);
    receive(poll, 2);
    fake_run_task(task, 1);
    check("third poll: back round to the heartbeat", writes == 1 && answered_id() == 0x5100);

    receive((uint8_t const[]){0x7E, 0x22, 0x7E, 0x1B, 0x7E, 0x1B}, 6);
    fake_run_task(task, 1);
    check_eq("two polls for Helm among others: two answers", writes, 2);

    /* A radio config reply chunk takes the next poll in place of a value:
       32 | 80 01 81 07 05 00. Sum 0x32+0x80+0x01+0x81+0x07+0x05 = 0x140,
       folded 0x41, checksum 0xBE. */
    uint32_t in0, out0, in, out;
    sport_get_cfg_counters(&in0, &out0);
    fake_cfg_stage_reply(&radio_cfg_link_sport, (uint8_t const[]){0x80, 0x01, 0x81, 0x07, 0x05, 0x00}, 6);
    receive(poll, 2);
    fake_run_task(task, 1);
    sport_get_cfg_counters(&in, &out);
    check_bytes("reply chunk: frame 0x32 instead of a value", txBytes, (uint8_t)txLen,
                (uint8_t const[]){0x32, 0x80, 0x01, 0x81, 0x07, 0x05, 0x00, 0xBE}, 8);
    check_eq("reply chunk counted", out - out0, 1);

    /* A short last chunk is padded to 6 bytes. Sum 0x32+0x41+0xAA+0xBB =
       0x1D8, folded 0xD9, checksum 0x26. */
    fake_cfg_stage_reply(&radio_cfg_link_sport, (uint8_t const[]){0x41, 0xAA, 0xBB}, 3);
    receive(poll, 2);
    fake_run_task(task, 1);
    check_bytes("short chunk: padded with zeros", txBytes, (uint8_t)txLen,
                (uint8_t const[]){0x32, 0x41, 0xAA, 0xBB, 0x00, 0x00, 0x00, 0x26}, 8);

    /* A reply for the CRSF link isn't S.Port's to send. */
    fake_cfg_stage_reply(&radio_cfg_link_crsf, (uint8_t const[]){0x80, 0x01}, 2);
    receive(poll, 2);
    fake_run_task(task, 1);
    check("another link's reply: telemetry as usual", writes == 1 && txBytes[0] == 0x10);
}

int main(void) {
    params_init();
    test_frames();
    test_encoding();
    test_polls();
    test_cfg_requests();
    test_task();
    printf("%s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
