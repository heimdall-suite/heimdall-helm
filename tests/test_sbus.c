/* PC tests for lib/rx/sbus.c (#107): channel unpacking, the flag bits,
   framing and the timeout backstop. Frames are built here bit by bit, a
   different method from sbus_decode()'s shifts, so the two don't share a
   mistake. sbus.c is included whole; the UART is a one-frame mailbox. */
#include "sbus.c"

#include <stdio.h>
#include <string.h>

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

/* ---- The board's UART: holds at most one frame ---- */

static uint8_t pending[SBUS_UART_FRAME_LEN];
static bool hasPending;

static int boundPort = -1;

/* The test board does SBUS on port A only. */
bool board_sbus_uart_init(uint8_t portIndex) {
    boundPort = portIndex == 0U ? 0 : -1;
    return boundPort == 0;
}

void board_sbus_uart_set_rx_task(TaskHandle_t task) {
    (void)task;
}

bool board_sbus_uart_take_frame(uint8_t out[SBUS_UART_FRAME_LEN]) {
    if (!hasPending) {
        return false;
    }
    memcpy(out, pending, SBUS_UART_FRAME_LEN);
    hasPending = false;
    return true;
}

/* 16 channels of 11 bits, least significant bit first, packed into bytes
   1-22 as one bit stream (the SBUS definition). */
static void send(uint16_t const ch[16], uint8_t flags) {
    memset(pending, 0, sizeof(pending));
    pending[0] = 0x0F;
    for (int bit = 0; bit < 16 * 11; bit++) {
        if ((ch[bit / 11] >> (bit % 11)) & 1U) {
            pending[1 + bit / 8] |= (uint8_t)(1U << (bit % 8));
        }
    }
    pending[23] = flags;
    pending[24] = 0x00;
    hasPending = true;
}

static RxFrame poll_once(void) {
    RxFrame f;
    rx_sbus_driver()->poll(&f);
    return f;
}

static void test_decode(void) {
    static uint16_t const patterns[][16] = {
        {172, 992, 1811, 0, 2047, 1, 1024, 1023, 0x555, 0x2AA, 7, 1500, 300, 1700, 999, 2000},
        {2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047, 2047},
        {1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 3, 5, 9, 17, 33},
    };
    for (size_t p = 0; p < sizeof(patterns) / sizeof(patterns[0]); p++) {
        send(patterns[p], 0);
        RxFrame const f = poll_once();
        bool same = true;
        for (int i = 0; i < 16; i++) {
            if (f.channels[i] != patterns[p][i]) {
                printf("        pattern %zu, CH%d: %u, want %u\n", p, i + 1, f.channels[i], patterns[p][i]);
                same = false;
            }
        }
        char what[64];
        snprintf(what, sizeof(what), "pattern %zu: all 16 channels unpacked", p);
        check(what, same);
    }
    /* Each channel alone: a bit leaking into a neighbour shows here. */
    bool isolated = true;
    for (int c = 0; c < 16; c++) {
        uint16_t ch[16] = {0};
        ch[c] = 2047;
        send(ch, 0);
        RxFrame const f = poll_once();
        for (int i = 0; i < 16; i++) {
            isolated = isolated && f.channels[i] == (i == c ? 2047 : 0);
        }
    }
    check("one channel at a time: no bits leak into the others", isolated);
}

static void test_flags(void) {
    uint16_t ch[16];
    for (int i = 0; i < 16; i++) {
        ch[i] = 992;
    }
    send(ch, 0);
    check_eq("clean frame: OK", poll_once().status, RX_STATUS_OK);

    uint32_t const lost = poll_once().frame_loss_count;
    send(ch, 0x04);
    RxFrame f = poll_once();
    check_eq("frame-lost bit: counted", f.frame_loss_count, lost + 1);
    check_eq("frame-lost bit alone: still OK", f.status, RX_STATUS_OK);

    send(ch, 0x08);
    check_eq("failsafe bit: FAILSAFE", poll_once().status, RX_STATUS_FAILSAFE);
    send(ch, 0x03); /* ch17/ch18 bits: not failsafe */
    check_eq("next clean frame: OK again", poll_once().status, RX_STATUS_OK);
}

static void test_framing(void) {
    uint16_t ch[16];
    for (int i = 0; i < 16; i++) {
        ch[i] = 1000;
    }
    send(ch, 0);
    poll_once();

    for (int i = 0; i < 16; i++) {
        ch[i] = 1500;
    }
    uint32_t const frames = poll_once().frame_count;
    send(ch, 0);
    pending[0] = 0x0E;
    check_eq("wrong header: ignored, last channels kept", poll_once().channels[0], 1000);
    send(ch, 0);
    pending[24] = 0x04;
    check_eq("wrong footer: ignored", poll_once().channels[0], 1000);
    send(ch, 0x08);
    pending[24] = 0x04;
    check_eq("wrong footer with failsafe bit: status unchanged", poll_once().status, RX_STATUS_OK);
    check_eq("bad frames: not counted", poll_once().frame_count, frames);
    send(ch, 0x08);
    check_eq("failsafe-bit frame: counted", poll_once().frame_count, frames + 1);
}

static void test_timeout(void) {
    uint16_t ch[16] = {0};
    fake_tick = 1000;
    send(ch, 0);
    check_eq("frame at t=1000: OK", poll_once().status, RX_STATUS_OK);
    fake_tick = 1000 + 41;
    RxFrame f = poll_once();
    check_eq("41 ms without a frame: still OK", f.status, RX_STATUS_OK);
    check_eq("... age 41 ms", f.last_frame_age_ms, 41);
    fake_tick = 1000 + 42;
    check_eq("42 ms (three 14 ms frames): FAILSAFE", poll_once().status, RX_STATUS_FAILSAFE);
    send(ch, 0);
    check_eq("next frame: OK again", poll_once().status, RX_STATUS_OK);

    /* The tick counter wraps after 49 days; elapsed time must not. */
    fake_tick = 0xFFFFFFF0U;
    send(ch, 0);
    poll_once();
    fake_tick = 0x00000010U; /* 32 ms later */
    check_eq("across the tick wrap, 32 ms: still OK", poll_once().status, RX_STATUS_OK);
    fake_tick = 0x00000030U;
    check_eq("across the tick wrap, 64 ms: FAILSAFE", poll_once().status, RX_STATUS_FAILSAFE);
}

/* #103: the driver binds input.port unless input.source is none. */
static void test_binding(void) {
    check("default: bound to input.port A", boundPort == 0);

    check("input.source none", param_set_checked(PARAM_INPUT_SOURCE, PARAM_PORT_SOURCE_NONE) == PARAM_OK);
    boundPort = 99;
    rx_sbus_driver()->init();
    check("source none: board not asked", boundPort == 99);
    check_eq("... FAILSAFE", poll_once().status, RX_STATUS_FAILSAFE);

    check("back to direct", param_set_checked(PARAM_INPUT_SOURCE, PARAM_PORT_SOURCE_DIRECT) == PARAM_OK);
    check("input.port B", param_set_port(PARAM_INPUT_PORT, 1U, PARAM_PORT_TRANSPORT_UART) == PARAM_OK);
    rx_sbus_driver()->init();
    check("a port the board can't do: refused", boundPort == -1);

    check("back to port A", param_set_port(PARAM_INPUT_PORT, 0U, PARAM_PORT_TRANSPORT_UART) == PARAM_OK);
    rx_sbus_driver()->init();
    check("port A again: bound", boundPort == 0);
}

int main(void) {
    params_init();
    fake_tick = 0;
    rx_sbus_driver()->init();
    check_eq("before any frame: FAILSAFE", poll_once().status, RX_STATUS_FAILSAFE);
    check_eq("before any frame: none counted", poll_once().frame_count, 0);
    test_decode();
    test_flags();
    test_framing();
    test_timeout();
    test_binding();
    printf("%s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
