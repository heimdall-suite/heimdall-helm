#include "rx.h"
#include "shared/rx_timeout.h"

#include "board_features.h"

#include "FreeRTOS.h"
#include "task.h"

#include <stdbool.h>
#include <string.h>

#if HELM_HAS_CRSF_UART
#include "board.h"
#if HELM_FEATURE_PARAMS_PERSIST
#include "params.h"
#endif
#endif

/* Radio config requests (#76) only where Helm can answer them: a
   receiver it sends CRSF to. */
#define CRSF_RADIO_CFG (HELM_HAS_CRSF_UART && HELM_HAS_CRSF_TX && HELM_FEATURE_TELEMETRY_CRSF && HELM_FEATURE_RADIO_CFG)
#if CRSF_RADIO_CFG
#include "radio_cfg.h"
#endif

/* Radio config request chunks queued, for `diag rx`. Written by the RX
   task only. */
static uint32_t cfgChunksIn;

/* CRSF driver (#9): the protocol an ExpressLRS or Crossfire receiver
   speaks to the flight controller, 420000 baud 8N1, not inverted.
   board.c owns the UART and hands over bytes (board_crsf_uart_*()) from
   the port `input.port` names; this file finds the frames in them, checks each one's CRC, and decodes RC
   channels and link statistics.

   Frame: sync/address, length (type + payload + CRC), type, payload,
   CRC8 (DVB-S2, poly 0xD5) over type and payload. From the CRSF spec as
   ExpressLRS and Betaflight implement it.

   Unlike SBUS there is no failsafe bit. An ELRS receiver with CRSF output
   simply stops sending channels when it loses the link, so the timeout is
   the main detection (.docs/architecture/receiver-to-servo.md,
   Failsafe). Link statistics with an uplink LQ of 0 count as loss too. */

#if HELM_HAS_CRSF_UART

/* Addresses a frame can start with: the flight controller (what a
   receiver sends to), the transmitter module and the radio. */
#define CRSF_ADDR_FLIGHT_CONTROLLER 0xC8U
#define CRSF_ADDR_TX_MODULE 0xEEU
#define CRSF_ADDR_RADIO 0xEAU

/* Length byte: type + payload + CRC, so 2..62; a whole frame is at most 64. */
#define CRSF_LEN_MIN 2U
#define CRSF_LEN_MAX 62U
#define CRSF_FRAME_MAX (CRSF_LEN_MAX + 2U)

#define CRSF_TYPE_LINK_STATISTICS 0x14U
#define CRSF_TYPE_RC_CHANNELS_PACKED 0x16U
#define CRSF_RC_PAYLOAD_LEN 22U /* 16 channels of 11 bits */
#define CRSF_LINK_PAYLOAD_LEN 10U

/* Extended frames from the radio's Lua (crossfireTelemetryPush): payload
   starts with destination and origin. 0x7A request, 0x7C write: the
   radio config protocol takes both (.docs/architecture/radio-config.md). */
#define CRSF_TYPE_RADIO_CFG_REQUEST 0x7AU
#define CRSF_TYPE_RADIO_CFG_WRITE 0x7CU

/* ELRS sends channels at its packet rate, 25 to 1000 Hz depending on the
   mode, so 100 ms is at least two missed frames at the slowest. */
#define CRSF_TIMEOUT_MS 100

static RxTimeoutWatchdog timeout_watchdog;
static RxFrame latest;
static RxLinkStats linkStats;

/* Bytes not yet consumed. buf[0] is always the candidate start of a frame. */
static uint8_t buf[CRSF_FRAME_MAX];
static uint8_t bufLen;

/* Whether a UART was set up this boot; input.port needs a reboot. */
static bool uartBound;

static uint8_t crsf_crc8(uint8_t const *data, uint8_t len) {
    uint8_t crc = 0;
    for (uint8_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc & 0x80U) ? (uint8_t)((crc << 1) ^ 0xD5U) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

static bool is_frame_start(uint8_t b) {
    return b == CRSF_ADDR_FLIGHT_CONTROLLER || b == CRSF_ADDR_TX_MODULE || b == CRSF_ADDR_RADIO;
}

/* 16 channels of 11 bits, least significant bit first, as one bit stream. */
static void unpack_channels(uint8_t const *p) {
    for (int ch = 0; ch < RX_MAX_CHANNELS; ch++) {
        unsigned const bit = (unsigned)ch * 11U;
        unsigned const byte = bit / 8U;
        uint32_t v = (uint32_t)p[byte] | ((uint32_t)p[byte + 1U] << 8);
        if (byte + 2U < CRSF_RC_PAYLOAD_LEN) {
            v |= (uint32_t)p[byte + 2U] << 16;
        }
        latest.channels[ch] = (uint16_t)((v >> (bit % 8U)) & 0x7FFU);
    }
}

/* One frame that passed its CRC: type at f[2], payload from f[3]. */
static void handle_frame(uint8_t const *f) {
    uint8_t const type = f[2];
    uint8_t const payloadLen = (uint8_t)(f[1] - 2U);
    uint8_t const *payload = &f[3];

    if (type == CRSF_TYPE_RC_CHANNELS_PACKED && payloadLen == CRSF_RC_PAYLOAD_LEN) {
        unpack_channels(payload);
        rx_timeout_note_valid_frame(&timeout_watchdog);
        latest.frame_count++;
        latest.status = RX_STATUS_OK;
    } else if (type == CRSF_TYPE_LINK_STATISTICS && payloadLen == CRSF_LINK_PAYLOAD_LEN) {
        linkStats.uplink_rssi1_dbm = (int16_t)-(int16_t)payload[0];
        linkStats.uplink_rssi2_dbm = (int16_t)-(int16_t)payload[1];
        linkStats.uplink_lq = payload[2];
        linkStats.uplink_snr_db = (int8_t)payload[3];
        linkStats.active_antenna = payload[4];
        linkStats.rf_mode = payload[5];
        linkStats.uplink_tx_power = payload[6];
        linkStats.downlink_rssi_dbm = (int16_t)-(int16_t)payload[7];
        linkStats.downlink_lq = payload[8];
        linkStats.downlink_snr_db = (int8_t)payload[9];
        linkStats.valid = true;
        if (linkStats.uplink_lq == 0U) {
            /* The receiver hears nothing from the radio. */
            latest.status = RX_STATUS_FAILSAFE;
        }
    }
#if CRSF_RADIO_CFG
    else if ((type == CRSF_TYPE_RADIO_CFG_REQUEST || type == CRSF_TYPE_RADIO_CFG_WRITE) && payloadLen > 2U &&
             payload[0] == CRSF_ADDR_FLIGHT_CONTROLLER && payload[1] == CRSF_ADDR_RADIO) {
        /* Queued for the radio config task; a full queue drops it and the
           radio retries. */
        if (radio_cfg_queue_chunk(&radio_cfg_link_crsf, &payload[2], (uint8_t)(payloadLen - 2U))) {
            cfgChunksIn++;
        }
    }
#endif
    /* Other types (telemetry from other devices, commands) aren't for us. */
}

static void drop(uint8_t count) {
    bufLen = (uint8_t)(bufLen - count);
    memmove(buf, &buf[count], bufLen);
}

/* Adds one byte, then consumes every complete frame at the front. After a
   bad length or CRC only the first byte is dropped and the rest is
   searched again, so a real frame start hidden inside a false one is
   still found. */
static void crsf_feed(uint8_t b) {
    buf[bufLen++] = b;
    while (bufLen > 0U) {
        if (!is_frame_start(buf[0])) {
            drop(1);
            continue;
        }
        if (bufLen < 2U) {
            return;
        }
        uint8_t const len = buf[1];
        if (len < CRSF_LEN_MIN || len > CRSF_LEN_MAX) {
            drop(1);
            continue;
        }
        if (bufLen < (uint8_t)(len + 2U)) {
            return; /* wait for the rest */
        }
        if (crsf_crc8(&buf[2], (uint8_t)(len - 1U)) == buf[len + 1U]) {
            handle_frame(buf);
            drop((uint8_t)(len + 2U));
        } else {
            latest.frame_loss_count++;
            drop(1);
        }
    }
}

static void crsf_init(void) {
    /* FAILSAFE until a frame arrives (OK is 0, so it must be set). */
    latest = (RxFrame){0};
    latest.status = RX_STATUS_FAILSAFE;
    linkStats = (RxLinkStats){0};
    bufLen = 0;

    /* Bind input.port unless input.source is none. Direct and onboard
       both name the UART in input.port (nexus_xr's onboard receiver is
       wired to one); the board says whether it can do CRSF there. An
       unbound driver reads nothing and stays FAILSAFE. */
    uartBound = false;
#if HELM_FEATURE_PARAMS_PERSIST
    uint32_t source = PARAM_PORT_SOURCE_NONE;
    uint32_t port = PARAM_PORT_UNSET;
    param_get_u32(PARAM_INPUT_SOURCE, &source);
    param_get_u32(PARAM_INPUT_PORT, &port);
    if (source != PARAM_PORT_SOURCE_NONE && port != PARAM_PORT_UNSET) {
        uartBound = board_crsf_uart_init((uint8_t)port);
    }
#endif
    rx_timeout_init(&timeout_watchdog, CRSF_TIMEOUT_MS);
}

static void crsf_poll(RxFrame *out) {
    while (uartBound && board_crsf_uart_available()) {
        crsf_feed(board_crsf_uart_read_byte());
    }

    if (rx_timeout_has_expired(&timeout_watchdog)) {
        latest.status = RX_STATUS_FAILSAFE;
    }

    latest.last_frame_age_ms =
        (xTaskGetTickCount() - timeout_watchdog.last_valid_frame_tick) * portTICK_PERIOD_MS;

    *out = latest;
}

bool rx_crsf_link_stats(RxLinkStats *out) {
    *out = linkStats;
    return linkStats.valid;
}

#if HELM_HAS_CRSF_TX
/* Telemetry to the receiver (#19): sync byte 0xC8, as Betaflight sends
   it, then length, type, payload and the same CRC as incoming frames.
   Only one task may call this. */
bool rx_crsf_send_frame(uint8_t type, uint8_t const *payload, uint8_t payloadLen) {
    if (!uartBound || payloadLen > CRSF_LEN_MAX - 2U) {
        return false;
    }
    static uint8_t frame[CRSF_FRAME_MAX];
    frame[0] = CRSF_ADDR_FLIGHT_CONTROLLER;
    frame[1] = (uint8_t)(payloadLen + 2U);
    frame[2] = type;
    memcpy(&frame[3], payload, payloadLen);
    frame[3U + payloadLen] = crsf_crc8(&frame[2], (uint8_t)(payloadLen + 1U));
    return board_crsf_uart_write(frame, (uint8_t)(payloadLen + 4U));
}
#else
bool rx_crsf_send_frame(uint8_t type, uint8_t const *payload, uint8_t payloadLen) {
    (void)type;
    (void)payload;
    (void)payloadLen;
    return false;
}
#endif /* HELM_HAS_CRSF_TX */

#else /* !HELM_HAS_CRSF_UART */

bool rx_crsf_send_frame(uint8_t type, uint8_t const *payload, uint8_t payloadLen) {
    (void)type;
    (void)payload;
    (void)payloadLen;
    return false;
}

/* No CRSF wiring on this board: FAILSAFE, never OK, or the servos would
   get made-up values. */
static void crsf_init(void) {
}

static void crsf_poll(RxFrame *out) {
    *out = (RxFrame){0};
    out->status = RX_STATUS_FAILSAFE;
}

bool rx_crsf_link_stats(RxLinkStats *out) {
    *out = (RxLinkStats){0};
    return false;
}

#endif /* HELM_HAS_CRSF_UART */

uint32_t rx_crsf_cfg_chunks_in(void) {
    return cfgChunksIn;
}

static const rx_driver_t driver = {
    .init = crsf_init,
    .poll = crsf_poll,
#if HELM_HAS_CRSF_UART
    .set_wake_task = board_crsf_uart_set_rx_task,
#endif
};

const rx_driver_t *rx_crsf_driver(void) {
    return &driver;
}
