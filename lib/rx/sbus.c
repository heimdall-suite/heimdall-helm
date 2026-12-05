#include "rx.h"
#include "shared/rx_timeout.h"

#include "board_features.h"

#include "FreeRTOS.h"
#include "task.h"

#include <stdbool.h>

#if HELM_HAS_SBUS_UART
#include "board.h"
#if HELM_FEATURE_PARAMS_PERSIST
#include "params.h"
#endif
#endif

/* SBUS driver (#8). board.c owns the UART, pin and DMA and hands over
   whole frames (board_sbus_uart_take_frame()); this file validates them,
   unpacks the channels, reads the frame-lost and failsafe bits, and keeps
   a timeout underneath as a backstop
   (.docs/architecture/receiver-to-servo.md, Failsafe). Boards without SBUS
   wiring get a stub that always reports FAILSAFE.

   Channel unpacking is from aoa-boat-controller's SbusReceiver, which
   follows bolderflight/sbus. Unlike it there's no byte-by-byte resync: a
   frame only arrives after a real idle gap, so a misaligned one is just
   dropped. "Fast SBUS" isn't handled. */

#if HELM_HAS_SBUS_UART

#define SBUS_HEADER_BYTE 0x0FU
#define SBUS_FOOTER_BYTE 0x00U

/* Flags byte. ch17/ch18 (bits 0/1) aren't part of RxFrame. */
#define SBUS_FLAG_BIT_FRAME_LOST 0x04U
#define SBUS_FLAG_BIT_FAILSAFE 0x08U

/* 14 ms frames; three missed ones declare the link dead even without
   the failsafe bit. */
#define SBUS_FRAME_PERIOD_MS 14
#define SBUS_TIMEOUT_MS (SBUS_FRAME_PERIOD_MS * 3)

static RxTimeoutWatchdog timeout_watchdog;
static RxFrame latest;

/* b[0] header, b[1..22] 16 channels of 11 bits LSB-first, b[23] flags,
   b[24] footer. */
static void sbus_decode(const uint8_t *b) {
    latest.channels[0] = (uint16_t)(b[1] | ((b[2] << 8) & 0x07FF));
    latest.channels[1] = (uint16_t)((b[2] >> 3) | ((b[3] << 5) & 0x07FF));
    latest.channels[2] = (uint16_t)((b[3] >> 6) | (b[4] << 2) | ((b[5] << 10) & 0x07FF));
    latest.channels[3] = (uint16_t)((b[5] >> 1) | ((b[6] << 7) & 0x07FF));
    latest.channels[4] = (uint16_t)((b[6] >> 4) | ((b[7] << 4) & 0x07FF));
    latest.channels[5] = (uint16_t)((b[7] >> 7) | (b[8] << 1) | ((b[9] << 9) & 0x07FF));
    latest.channels[6] = (uint16_t)((b[9] >> 2) | ((b[10] << 6) & 0x07FF));
    latest.channels[7] = (uint16_t)((b[10] >> 5) | ((b[11] << 3) & 0x07FF));
    latest.channels[8] = (uint16_t)(b[12] | ((b[13] << 8) & 0x07FF));
    latest.channels[9] = (uint16_t)((b[13] >> 3) | ((b[14] << 5) & 0x07FF));
    latest.channels[10] = (uint16_t)((b[14] >> 6) | (b[15] << 2) | ((b[16] << 10) & 0x07FF));
    latest.channels[11] = (uint16_t)((b[16] >> 1) | ((b[17] << 7) & 0x07FF));
    latest.channels[12] = (uint16_t)((b[17] >> 4) | ((b[18] << 4) & 0x07FF));
    latest.channels[13] = (uint16_t)((b[18] >> 7) | (b[19] << 1) | ((b[20] << 9) & 0x07FF));
    latest.channels[14] = (uint16_t)((b[20] >> 2) | ((b[21] << 6) & 0x07FF));
    latest.channels[15] = (uint16_t)((b[21] >> 5) | ((b[22] << 3) & 0x07FF));
}

static void sbus_init(void) {
    /* FAILSAFE until a frame arrives (OK is 0, so it must be set). The
       timeout starts now, giving the receiver SBUS_TIMEOUT_MS to start. */
    latest = (RxFrame){0};
    latest.status = RX_STATUS_FAILSAFE;

    /* Bind input.port unless input.source is none (#103), as CRSF does; the
       board says whether it can do SBUS there. An unbound driver gets no
       frames and stays FAILSAFE. */
#if HELM_FEATURE_PARAMS_PERSIST
    uint32_t source = PARAM_PORT_SOURCE_NONE;
    uint32_t port = PARAM_PORT_UNSET;
    param_get_u32(PARAM_INPUT_SOURCE, &source);
    param_get_u32(PARAM_INPUT_PORT, &port);
    if (source != PARAM_PORT_SOURCE_NONE && port != PARAM_PORT_UNSET) {
        (void)board_sbus_uart_init((uint8_t)port);
    }
#else
#error "sbus.c reads input.port and input.source from lib/params (#103)"
#endif
    rx_timeout_init(&timeout_watchdog, SBUS_TIMEOUT_MS);
}

static void sbus_poll(RxFrame *out) {
    uint8_t raw[SBUS_UART_FRAME_LEN];

    if (board_sbus_uart_take_frame(raw) && raw[0] == SBUS_HEADER_BYTE &&
        raw[SBUS_UART_FRAME_LEN - 1] == SBUS_FOOTER_BYTE) {
        sbus_decode(raw);

        /* Any well-formed frame, failsafe bit or not, shows the wire and
           receiver are alive. */
        rx_timeout_note_valid_frame(&timeout_watchdog);
        latest.frame_count++;

        bool const frameLost = (raw[23] & SBUS_FLAG_BIT_FRAME_LOST) != 0;
        bool const failsafe = (raw[23] & SBUS_FLAG_BIT_FAILSAFE) != 0;

        if (frameLost) {
            latest.frame_loss_count++;
        }
        latest.status = failsafe ? RX_STATUS_FAILSAFE : RX_STATUS_OK;
    }
    /* No new frame, or a bad one: keep the last channels and status. */

    /* Backstop: nothing well-formed for SBUS_TIMEOUT_MS means FAILSAFE,
       whatever the last frame said. */
    if (rx_timeout_has_expired(&timeout_watchdog)) {
        latest.status = RX_STATUS_FAILSAFE;
    }

    latest.last_frame_age_ms =
        (xTaskGetTickCount() - timeout_watchdog.last_valid_frame_tick) * portTICK_PERIOD_MS;

    *out = latest;
}

#else /* !HELM_HAS_SBUS_UART */

/* No SBUS wiring on this board: FAILSAFE, never OK, or the servos
   would get made-up values. */
static void sbus_init(void) {
}

static void sbus_poll(RxFrame *out) {
    *out = (RxFrame){0};
    out->status = RX_STATUS_FAILSAFE;
}

#endif /* HELM_HAS_SBUS_UART */

static const rx_driver_t driver = {
    .init = sbus_init,
    .poll = sbus_poll,
#if HELM_HAS_SBUS_UART
    .set_wake_task = board_sbus_uart_set_rx_task,
#endif
};

const rx_driver_t *rx_sbus_driver(void) {
    return &driver;
}
