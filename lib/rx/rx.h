#ifndef HELM_RX_H
#define HELM_RX_H

#include <stdbool.h>
#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"

/* Receiver drivers (sbus.c, crsf.c), both built on every board and chosen
   at run time through a small vtable
   (.docs/architecture/module-architecture.md, RX case study). Status has
   two tiers only; .docs/architecture/receiver-to-servo.md explains why. */

#define RX_MAX_CHANNELS 16

/* Raw channel range, as SBUS (via bolderflight/sbus) encodes it: 172, 992,
   1811 = 988, 1500, 2012 us (us = raw * 0.625 + 880). Confirmed with a
   real 3-position switch (#34). */
#define RX_CHANNEL_RAW_MIN 172U
#define RX_CHANNEL_RAW_MAX 1811U
#define RX_CHANNEL_RAW_CENTER 992U

typedef enum {
    RX_STATUS_OK,       /* covers both a fresh frame and a currently-stale-
                            but-not-yet-timed-out one -- both look the same
                            to a consumer: use what's in the struct. */
    RX_STATUS_FAILSAFE, /* latched loss -- see rx_timeout.h and each
                            driver's own detection (protocol bits and/or
                            the shared timeout watchdog). */
} RxStatus;

typedef struct {
    uint16_t channels[RX_MAX_CHANNELS];
    RxStatus status;

    /* Diagnostic only -- for logging/telemetry (link-quality, frame-loss
       rate), not control-relevant. Nothing in the mapping stage or below
       should branch on these. */
    uint32_t last_frame_age_ms; /* counts from boot until the first frame */
    uint32_t frame_loss_count;
    /* Well-formed frames since boot (SBUS: any, failsafe bit or not; CRSF:
       channel frames). 0 = no receiver has sent anything yet, as opposed
       to one that went quiet (#136). */
    uint32_t frame_count;
} RxFrame;

/* One instance per driver, so both can be built without clashing at link
   time. */
typedef struct {
    void (*init)(void);
    void (*poll)(RxFrame *out);
    /* Optional (NULL): the driver notifies this task when a frame has
       arrived (#78), so RX doesn't have to wait for its timeout. */
    void (*set_wake_task)(TaskHandle_t task);
} rx_driver_t;

const rx_driver_t *rx_sbus_driver(void);
const rx_driver_t *rx_crsf_driver(void);

/* CRSF's link statistics (frame 0x14), as the receiver last sent them.
   Diagnostic only, like RxFrame's age and loss count. "Uplink" is radio
   to receiver, "downlink" the telemetry back. */
typedef struct {
    bool valid;               /* at least one has arrived since start */
    int16_t uplink_rssi1_dbm; /* antenna 1 */
    int16_t uplink_rssi2_dbm; /* antenna 2 */
    uint8_t uplink_lq;        /* link quality, % of packets received */
    int8_t uplink_snr_db;
    uint8_t active_antenna;
    uint8_t rf_mode;          /* ELRS: packet rate index */
    uint8_t uplink_tx_power;  /* the radio's power setting, an index */
    int16_t downlink_rssi_dbm;
    uint8_t downlink_lq;
    int8_t downlink_snr_db;
} RxLinkStats;

/* False (and zeros) until the CRSF driver has received one, or on a board
   without CRSF. */
bool rx_crsf_link_stats(RxLinkStats *out);

/* Radio config request chunks (#76) queued from CRSF frames 0x7A/0x7C.
   Always 0 where Helm can't answer over CRSF. */
uint32_t rx_crsf_cfg_chunks_in(void);

/* Sends one CRSF frame to the receiver, for telemetry (#19). False when
   the board has no CRSF TX line (HELM_HAS_CRSF_TX), when CRSF isn't the
   receiver this boot, or when the payload is too long (60 bytes at most).
   One caller only. */
bool rx_crsf_send_frame(uint8_t type, uint8_t const *payload, uint8_t payloadLen);

/* Values of `input.protocol` (#55). Plain numbers because settings are
   stored as u32; params.c writes them as literals (it can't include this
   file). */
#define RX_INPUT_MODE_SBUS 0U
#define RX_INPUT_MODE_CRSF 1U

/* Picks the driver from `input.protocol` (the board's
   HELM_RX_DEFAULT_PROTOCOL_* without a settings store), initialises it and
   starts the RX task. */
void rx_start(void);

/* Polls the driver and publishes into RX's queue. Public only so
   rx_start() can seed the queue; otherwise only the RX task calls it. */
void rx_poll(void);

void rx_get_latest(RxFrame *out);

#endif /* HELM_RX_H */
