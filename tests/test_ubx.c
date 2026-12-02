/* PC tests for lib/sensors/ubx.c: frames, CFG-VALSET and the receive
   parser. The expected bytes are worked out by hand: the MON-VER poll and
   an ACK-ACK as u-blox documents them, and a VALSET whose checksum was
   computed step by step (the same method gives the published 10 Hz
   example, version 1: ... 21 30 64 00 52 C3). */
#include "ubx.h"

#include <stdio.h>
#include <string.h>

static int failures;

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

static void check_bytes(char const *what, uint8_t const *got, uint16_t gotLen, uint8_t const *want,
                        uint16_t wantLen) {
    bool const ok = gotLen == wantLen && memcmp(got, want, wantLen) == 0;
    printf("%s %s:", ok ? "  ok  " : " FAIL ", what);
    for (uint16_t i = 0; i < gotLen; i++) {
        printf(" %02X", got[i]);
    }
    printf("\n");
    failures += ok ? 0 : 1;
}

static void test_frames(void) {
    uint8_t f[64];
    uint16_t n = ubx_frame(UBX_CLASS_MON, UBX_ID_MON_VER, NULL, 0, f, sizeof(f));
    check_bytes("MON-VER poll", f, n, (uint8_t const[]){0xB5, 0x62, 0x0A, 0x04, 0x00, 0x00, 0x0E, 0x34}, 8);

    n = ubx_frame(UBX_CLASS_ACK, UBX_ID_ACK_ACK, (uint8_t const[]){0x06, 0x8A}, 2, f, sizeof(f));
    check_bytes("ACK-ACK of CFG-VALSET", f, n, (uint8_t const[]){0xB5, 0x62, 0x05, 0x01, 0x02, 0x00, 0x06, 0x8A, 0x98, 0xC1},
                10);

    check("too small a buffer: 0", ubx_frame(UBX_CLASS_MON, UBX_ID_MON_VER, NULL, 0, f, 7) == 0);
}

static void test_valset(void) {
    uint8_t f[200];
    UbxKeyValue const rate[] = {{UBX_KEY_RATE_MEAS, 100}};
    uint16_t n = ubx_valset(UBX_LAYER_RAM, rate, 1, f, sizeof(f));
    check_bytes("VALSET RATE-MEAS 100 ms, RAM", f, n,
                (uint8_t const[]){0xB5, 0x62, 0x06, 0x8A, 0x0A, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0x00, 0x21, 0x30,
                                  0x64, 0x00, 0x51, 0xB9},
                18);

    /* One byte values for U1/E1 keys, two for U2. */
    UbxKeyValue const mixed[] = {{UBX_KEY_NAVSPG_DYNMODEL, UBX_DYNMODEL_SEA}, {UBX_KEY_NMEA_GSV_UART1, 0}};
    n = ubx_valset(UBX_LAYER_RAM | UBX_LAYER_BBR, mixed, 2, f, sizeof(f));
    check("VALSET payload: header + (4+1) + (4+1)", n == UBX_OVERHEAD + 4 + 5 + 5 && f[4] == 14 && f[7] == 0x03);
    check("DYNMODEL key little-endian, then 5",
          f[10] == 0x21 && f[11] == 0x00 && f[12] == 0x11 && f[13] == 0x20 && f[14] == 5);
    check("GSV_UART1 key, then 0", f[15] == 0xC5 && f[16] == 0x00 && f[17] == 0x91 && f[18] == 0x20 && f[19] == 0);

    UbxKeyValue const eight[] = {{0x50000001UL, 1}};
    check("an 8-byte key is refused", ubx_valset(UBX_LAYER_RAM, eight, 1, f, sizeof(f)) == 0);
    check("too small a buffer: 0", ubx_valset(UBX_LAYER_RAM, rate, 1, f, 17) == 0);
}

static int feed(UbxParser *p, uint8_t const *bytes, int len) {
    int frames = 0;
    for (int i = 0; i < len; i++) {
        frames += ubx_parser_feed(p, bytes[i]) ? 1 : 0;
    }
    return frames;
}

static void test_parser(void) {
    static UbxParser p;
    ubx_parser_reset(&p);
    uint8_t const ack[] = {0xB5, 0x62, 0x05, 0x01, 0x02, 0x00, 0x06, 0x8A, 0x98, 0xC1};
    check("ACK-ACK parsed", feed(&p, ack, sizeof(ack)) == 1 && p.cls == 0x05 && p.id == 0x01 && p.len == 2 &&
                                p.payload[0] == 0x06 && p.payload[1] == 0x8A);
    check("idle after a frame", !ubx_parser_busy(&p));

    uint8_t bad[sizeof(ack)];
    memcpy(bad, ack, sizeof(ack));
    bad[9] ^= 1;
    check("bad checksum: no frame", feed(&p, bad, sizeof(bad)) == 0 && !ubx_parser_busy(&p));

    check("B5 not followed by 62: back to idle",
          feed(&p, (uint8_t const[]){0xB5, 0x24}, 2) == 0 && !ubx_parser_busy(&p));

    /* A payload byte that is '$' stays inside the frame. */
    uint8_t f[32];
    uint16_t const n = ubx_frame(0x01, 0x02, (uint8_t const[]){'$', 'G', 'P'}, 3, f, sizeof(f));
    int frames = 0;
    bool busyThroughout = true;
    for (uint16_t i = 0; i < n; i++) {
        frames += ubx_parser_feed(&p, f[i]) ? 1 : 0;
        busyThroughout = busyThroughout && (i == n - 1 || ubx_parser_busy(&p));
    }
    check("'$' in a payload: busy to the end, one frame", frames == 1 && busyThroughout && p.payload[0] == '$');

    /* Longer than the buffer: read to its end, dropped, then in sync again. */
    static uint8_t big[UBX_MAX_PAYLOAD + 50 + UBX_OVERHEAD];
    static uint8_t payload[UBX_MAX_PAYLOAD + 50];
    memset(payload, 0x41, sizeof(payload));
    uint16_t const bn = ubx_frame(0x0A, 0x04, payload, sizeof(payload), big, sizeof(big));
    check("oversized frame: dropped", bn > 0 && feed(&p, big, bn) == 0 && !ubx_parser_busy(&p));
    check("the next frame still parses", feed(&p, ack, sizeof(ack)) == 1);
}

int main(void) {
    test_frames();
    test_valset();
    test_parser();
    printf("%s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
