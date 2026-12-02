#ifndef HELM_RX_H
#define HELM_RX_H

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
    uint32_t last_frame_age_ms;
    uint32_t frame_loss_count;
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
