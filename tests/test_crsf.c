/* PC tests for lib/rx/crsf.c (#9): the CRC, channel unpacking, link
   statistics, finding frames in a byte stream (split, back to back,
   garbage, false starts) and the timeout. Channels are packed here bit by
   bit, a different method from unpack_channels(), so the two don't share
   a mistake. crsf.c is included whole; the UART is a byte queue. */
#include "crsf.c"

#include <stdio.h>
#include <string.h>

#include "fake_radio_cfg.h"
#include "fake_rtos.h"
#include "params.h"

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

/* ---- The board's UART: a byte queue ---- */

static uint8_t rxq[1024];
static unsigned rxHead, rxTail;

/* The ports the fake board can do CRSF on: A and E. */
static int initPort = -1;

bool board_crsf_uart_init(uint8_t portIndex) {
    initPort = portIndex;
    return portIndex == 0 || portIndex == 4;
}

void board_crsf_uart_set_rx_task(TaskHandle_t task) {
    (void)task;
}

bool board_crsf_uart_available(void) {
    return rxTail != rxHead;
}

uint8_t board_crsf_uart_read_byte(void) {
    return rxq[rxTail++];
}

/* What rx_crsf_send_frame() hands the board. */
static uint8_t txq[256];
static unsigned txLen;

bool board_crsf_uart_write(uint8_t const *data, uint8_t len) {
    memcpy(&txq[txLen], data, len);
    txLen += len;
    return true;
}

static void put(uint8_t const *bytes, unsigned n) {
    memcpy(&rxq[rxHead], bytes, n);
    rxHead += n;
}

static void reset_uart(void) {
    rxHead = rxTail = 0;
}

/* A whole frame: address, length, type, payload, CRC. Returns its size. */
static unsigned build(uint8_t *out, uint8_t addr, uint8_t type, uint8_t const *payload, uint8_t len) {
    out[0] = addr;
    out[1] = (uint8_t)(len + 2U);
    out[2] = type;
    memcpy(&out[3], payload, len);
    out[3 + len] = crsf_crc8(&out[2], (uint8_t)(len + 1U));
    return 4U + len;
}

static unsigned build_rc(uint8_t *out, uint16_t const ch[16]) {
    uint8_t payload[22] = {0};
    for (int bit = 0; bit < 16 * 11; bit++) {
        if ((ch[bit / 11] >> (bit % 11)) & 1U) {
            payload[bit / 8] |= (uint8_t)(1U << (bit % 8));
        }
    }
    return build(out, 0xC8, 0x16, payload, sizeof(payload));
}

static void send_rc(uint16_t const ch[16]) {
    uint8_t f[64];
    put(f, build_rc(f, ch));
}

static void send_link(uint8_t uplinkLq) {
    /* RSSI 1/2 as positive numbers meaning negative dBm, LQ, SNR -5,
       antenna 1, rf mode 4, power 3, downlink -60 dBm, 99 %, SNR 8. */
    uint8_t const payload[10] = {45, 50, uplinkLq, (uint8_t)-5, 1, 4, 3, 60, 99, 8};
    uint8_t f[64];
    put(f, build(f, 0xC8, 0x14, payload, sizeof(payload)));
}

static RxFrame poll_once(void) {
    RxFrame f;
    rx_crsf_driver()->poll(&f);
    return f;
}

static bool same_channels(RxFrame const *f, uint16_t const ch[16]) {
    for (int i = 0; i < 16; i++) {
        if (f->channels[i] != ch[i]) {
            printf("        CH%d: %u, want %u\n", i + 1, f->channels[i], ch[i]);
            return false;
        }
    }
    return true;
}

static void start(void) {
    fake_tick = 1000;
    reset_uart();
    rx_crsf_driver()->init();
}

static uint16_t const kCenter[16] = {992, 992, 992, 992, 992, 992, 992, 992,
                                     992, 992, 992, 992, 992, 992, 992, 992};
static uint16_t const kMixed[16] = {172, 992, 1811, 0, 2047, 1, 1024, 1023, 0x555, 0x2AA, 7, 1500, 300, 1700, 999, 2000};

static void test_crc(void) {
    /* CRC-8/DVB-S2's published check value. */
    check_eq("CRC8 DVB-S2 of \"123456789\"", crsf_crc8((uint8_t const *)"123456789", 9), 0xBC);
}

static void test_decode(void) {
    static uint16_t const patterns[][16] = {
        {172, 992, 1811, 0, 2047, 1, 1024, 1023, 0x555, 0x2AA, 7, 1500, 300, 1700, 999, 2000},
        {2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047},
        {1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 3, 5, 9, 17, 33},
    };
    start();
    check("before any frame: FAILSAFE", poll_once().status == RX_STATUS_FAILSAFE);
    check_eq("before any frame: none counted", (long)poll_once().frame_count, 0);
    for (size_t p = 0; p < sizeof(patterns) / sizeof(patterns[0]); p++) {
        send_rc(patterns[p]);
        RxFrame const f = poll_once();
        char what[48];
        snprintf(what, sizeof(what), "pattern %zu: all 16 channels, OK", p);
        check(what, same_channels(&f, patterns[p]) && f.status == RX_STATUS_OK);
    }
}

static void test_stream(void) {
    uint8_t f[64];

    start();
    uint8_t const garbage[] = {0x00, 0xFF, 0x16, 0x18, 0x55};
    put(garbage, sizeof(garbage));
    send_rc(kMixed);
    RxFrame r = poll_once();
    check("garbage before a frame: frame found", same_channels(&r, kMixed) && r.status == RX_STATUS_OK);

    /* One byte per poll: the parser keeps a partial frame between polls. */
    start();
    unsigned const n = build_rc(f, kMixed);
    bool okOnlyAtEnd = true;
    for (unsigned i = 0; i < n; i++) {
        put(&f[i], 1);
        r = poll_once();
        bool const last = i == n - 1;
        okOnlyAtEnd = okOnlyAtEnd && ((r.status == RX_STATUS_OK) == last);
    }
    check("split byte by byte: OK only after the last byte", okOnlyAtEnd && same_channels(&r, kMixed));

    /* Link statistics and channels back to back in one poll. */
    start();
    send_link(100);
    send_rc(kMixed);
    r = poll_once();
    RxLinkStats s;
    check("back to back: both frames used", rx_crsf_link_stats(&s) && same_channels(&r, kMixed));
    check_eq("back to back: only the channel frame counted", (long)r.frame_count, 1);

    /* A bad CRC: dropped and counted, the old channels stay. */
    start();
    send_rc(kCenter);
    poll_once();
    unsigned const m = build_rc(f, kMixed);
    f[m - 1] ^= 0x01;
    put(f, m);
    r = poll_once();
    check_eq("bad CRC: counted", (long)r.frame_loss_count, 1);
    check("bad CRC: channels unchanged", same_channels(&r, kCenter));
    send_rc(kMixed);
    r = poll_once();
    check("next good frame: decoded", same_channels(&r, kMixed));

    /* A stray start byte followed by a plausible length: the parser waits
       for that many bytes, the CRC fails, and the real frame inside them
       must still be found. */
    start();
    uint8_t const stray[] = {0xC8, 0x0A};
    put(stray, sizeof(stray));
    send_rc(kMixed);
    r = poll_once();
    check("false start before a frame: frame still found", same_channels(&r, kMixed) && r.status == RX_STATUS_OK);

    /* RC type with the wrong length: ignored. */
    start();
    uint8_t shortPayload[20] = {0};
    put(f, build(f, 0xC8, 0x16, shortPayload, sizeof(shortPayload)));
    r = poll_once();
    check("RC frame of the wrong length: ignored", r.status == RX_STATUS_FAILSAFE);

    /* Another type, longest allowed: skipped whole, then channels. */
    start();
    uint8_t big[60];
    memset(big, 0xC8, sizeof(big)); /* full of start bytes, to tempt a resync */
    put(f, build(f, 0xEA, 0x7F, big, sizeof(big)));
    send_rc(kMixed);
    r = poll_once();
    check("longest other frame, then channels", same_channels(&r, kMixed) && r.frame_loss_count == 0);
}

static void test_link_stats(void) {
    RxLinkStats s;
    start();
    check("no link statistics yet", !rx_crsf_link_stats(&s));
    send_rc(kCenter);
    send_link(87);
    RxFrame r = poll_once();
    check("link statistics arrived", rx_crsf_link_stats(&s));
    check("uplink RSSI as negative dBm", s.uplink_rssi1_dbm == -45 && s.uplink_rssi2_dbm == -50);
    check("uplink LQ and signed SNR", s.uplink_lq == 87 && s.uplink_snr_db == -5);
    check("antenna, rf mode, power", s.active_antenna == 1 && s.rf_mode == 4 && s.uplink_tx_power == 3);
    check("downlink", s.downlink_rssi_dbm == -60 && s.downlink_lq == 99 && s.downlink_snr_db == 8);
    check("LQ 87: still OK", r.status == RX_STATUS_OK);

    send_link(0);
    r = poll_once();
    check("uplink LQ 0: FAILSAFE", r.status == RX_STATUS_FAILSAFE);
    send_rc(kCenter);
    r = poll_once();
    check("channels again: OK", r.status == RX_STATUS_OK);
}

static void test_binding(void) {
    uint8_t f[64];
    unsigned const n = build_rc(f, kCenter);

    initPort = -1;
    start();
    check_eq("input.port's default is bound", initPort, 0);

    check("set input.port E", param_set_u32(PARAM_INPUT_PORT, 4));
    initPort = -1;
    start();
    put(f, n);
    check("port E: bound, frames decode", initPort == 4 && poll_once().status == RX_STATUS_OK);

    check("set input.port G", param_set_u32(PARAM_INPUT_PORT, 6));
    start();
    put(f, n);
    RxFrame r = poll_once();
    check("a port the board can't do: FAILSAFE, bytes not read", r.status == RX_STATUS_FAILSAFE && rxTail == 0);

    check("set input.port A, source none", param_set_u32(PARAM_INPUT_PORT, 0) &&
                                               param_set_u32(PARAM_INPUT_SOURCE, PARAM_PORT_SOURCE_NONE));
    initPort = -1;
    start();
    put(f, n);
    r = poll_once();
    check("source none: no UART set up, FAILSAFE", initPort == -1 && r.status == RX_STATUS_FAILSAFE);

    check("back to source direct", param_set_u32(PARAM_INPUT_SOURCE, PARAM_PORT_SOURCE_DIRECT));
}

/* Telemetry out (#19): the frame is what build() makes, independently of
   crsf.c's own framing; nothing goes out unbound or too long. */
static void test_send_frame(void) {
    static char const text[] = "LIMIT 7.0";
    uint8_t want[64];
    unsigned const wantLen = build(want, 0xC8, 0x21, (uint8_t const *)text, sizeof(text));

    start();
    txLen = 0;
    check("bound: sent", rx_crsf_send_frame(0x21, (uint8_t const *)text, sizeof(text)));
    check("bytes: sync, length, type, text and zero, CRC",
          txLen == wantLen && memcmp(txq, want, wantLen) == 0);

    uint8_t big[61] = {0};
    txLen = 0;
    check("61-byte payload: refused", !rx_crsf_send_frame(0x21, big, sizeof(big)) && txLen == 0);
    check("60-byte payload: sent", rx_crsf_send_frame(0x21, big, 60) && txLen == 64);

    check("set input.port G", param_set_u32(PARAM_INPUT_PORT, 6));
    start();
    txLen = 0;
    check("unbound: refused, nothing sent", !rx_crsf_send_frame(0x21, (uint8_t const *)text, sizeof(text)) &&
                                               txLen == 0);
    check("back to port A", param_set_u32(PARAM_INPUT_PORT, 0));
}

/* Radio config requests (#76): extended frames 0x7A and 0x7C, addressed
   to Helm (0xC8) from the radio (0xEA). The chunk is what follows the
   two addresses. */
static void test_radio_cfg(void) {
    start();
    uint8_t f[64];
    fake_cfg_queued_count = 0;

    put(f, build(f, 0xC8, 0x7A, (uint8_t const[]){0xC8, 0xEA, 0x80, 0x01, 0x01, 0x07, 0x00}, 7));
    poll_once();
    check("0x7A: chunk queued on the CRSF link",
          fake_cfg_queued_count == 1 && fake_cfg_queued_link == &radio_cfg_link_crsf && fake_cfg_queued_len == 5 &&
              memcmp(fake_cfg_queued, (uint8_t const[]){0x80, 0x01, 0x01, 0x07, 0x00}, 5) == 0);

    put(f, build(f, 0xC8, 0x7C, (uint8_t const[]){0xC8, 0xEA, 0x80, 0x01, 0x05, 0x08, 0x00}, 7));
    poll_once();
    check("0x7C: queued too", fake_cfg_queued_count == 2 && fake_cfg_queued[2] == 0x05);

    put(f, build(f, 0xC8, 0x7A, (uint8_t const[]){0xC8, 0xEE, 0x80, 0x01, 0x01, 0x07, 0x00}, 7));
    put(f, build(f, 0xC8, 0x7A, (uint8_t const[]){0xEA, 0xC8, 0x80, 0x01, 0x01, 0x07, 0x00}, 7));
    put(f, build(f, 0xC8, 0x7A, (uint8_t const[]){0xC8, 0xEA}, 2));
    poll_once();
    check_eq("not from the radio, not to Helm, or no chunk: dropped", fake_cfg_queued_count, 2);
    check_eq("diag rx's cfg_in counts the two queued", (long)rx_crsf_cfg_chunks_in(), 2);
}

static void test_timeout(void) {
    start();
    send_rc(kCenter);
    poll_once();
    fake_tick = 1000 + 99;
    RxFrame r = poll_once();
    check("99 ms without a frame: OK", r.status == RX_STATUS_OK);
    check_eq("age", (long)r.last_frame_age_ms, 99);
    fake_tick = 1000 + 100;
    check("100 ms: FAILSAFE", poll_once().status == RX_STATUS_FAILSAFE);
    send_rc(kCenter);
    check("a frame again: OK", poll_once().status == RX_STATUS_OK);

    /* Across the tick counter's wrap. */
    fake_tick = 0xFFFFFFF0U;
    send_rc(kCenter);
    poll_once();
    fake_tick = 0x00000040U; /* 80 ms later */
    check("across the wrap, 80 ms: OK", poll_once().status == RX_STATUS_OK);
    fake_tick = 0x00000060U; /* 112 ms later */
    check("across the wrap, 112 ms: FAILSAFE", poll_once().status == RX_STATUS_FAILSAFE);
}

int main(void) {
    params_init();
    test_crc();
    test_decode();
    test_stream();
    test_link_stats();
    test_timeout();
    test_binding();
    test_send_frame();
    test_radio_cfg();
    printf("%s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
