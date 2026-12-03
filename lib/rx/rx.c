#include "rx.h"

#include "board_features.h"
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "task_priorities.h"
#include "supervisor.h"
#include "pipeline.h"

#if HELM_FEATURE_PARAMS_PERSIST
#include "params.h"
#endif

/* Protocol without a settings store; also the default of `input.protocol`. */
#if HELM_RX_DEFAULT_PROTOCOL_SBUS && HELM_RX_DEFAULT_PROTOCOL_CRSF
#error "board_features.h must set exactly one of HELM_RX_DEFAULT_PROTOCOL_SBUS/_CRSF"
#elif HELM_RX_DEFAULT_PROTOCOL_CRSF
#define RX_DEFAULT_INPUT_MODE RX_INPUT_MODE_CRSF
#elif HELM_RX_DEFAULT_PROTOCOL_SBUS
#define RX_DEFAULT_INPUT_MODE RX_INPUT_MODE_SBUS
#else
#error "board_features.h must set exactly one of HELM_RX_DEFAULT_PROTOCOL_SBUS/_CRSF"
#endif

/* Binds the active driver and forwards to it. Which one is a run-time pick
   (.docs/architecture/module-architecture.md, RX case study). */

/* RX runs when the active driver has a frame (#78), or after this long
   without one, so signal loss is still detected -- well inside sbus.c's
   42ms limit (crsf.c's is 100ms). Drivers without a wake (a board without
   that protocol's UART) run on the timeout alone. */
#define RX_WAKE_TIMEOUT_MS 10

static const rx_driver_t *active_driver;
static QueueHandle_t rx_queue;

/* After a start-up, a lost link or a receiver failsafe, wait this long
   after the first frame without the failsafe flag before trusting it
   (#66): an X8R's first frames carry wrong channels with the flag clear
   (one restart measured: 45ms for CH9-16, 126ms for CH4). Only a new
   failsafe restarts it, so a weak link can't hold it off forever. */
#define RX_SETTLE_MS 200

static void rx_settle(RxFrame *frame) {
    static bool clear;   /* no failsafe since clearSince */
    static bool settled; /* ...for RX_SETTLE_MS */
    static TickType_t clearSince;

    if (frame->status == RX_STATUS_FAILSAFE) {
        clear = settled = false;
        return;
    }
    if (!clear) {
        clear = true;
        clearSince = xTaskGetTickCount();
    }
    if (!settled && (xTaskGetTickCount() - clearSince) >= pdMS_TO_TICKS(RX_SETTLE_MS)) {
        settled = true;
    }
    if (!settled) {
        frame->status = RX_STATUS_FAILSAFE;
    }
}

void rx_poll(void) {
    RxFrame frame;
    active_driver->poll(&frame);
    rx_settle(&frame);
    xQueueOverwrite(rx_queue, &frame);
}

static void rx_task(void *arg) {
    (void)arg;

    /* Registers from its own task: supervisor_register() is made safe for
       tasks registering at the same time. */
    RxFrame fallback = {0};
    fallback.status = RX_STATUS_FAILSAFE;
    SupervisorHandle handle = supervisor_register("rx", rx_queue, &fallback, sizeof(fallback),
                                                   pdMS_TO_TICKS(PIPELINE_SUPERVISOR_LIMIT_MS));

    if (active_driver->set_wake_task != NULL) {
        active_driver->set_wake_task(xTaskGetCurrentTaskHandle());
    }

    for (;;) {
        pipeline_wait(RX_WAKE_TIMEOUT_MS);
        rx_poll();
        supervisor_kick(handle);
        pipeline_wake(PIPELINE_STAGE_MAPPING);
    }
}

void rx_start(void) {
#if HELM_FEATURE_PARAMS_PERSIST
    /* input.protocol, read once (#55). PARAM_INPUT_MODE (#10) is no longer
       read. The initial value only guards against a bad id. */
    uint32_t mode = RX_DEFAULT_INPUT_MODE;
    param_get_u32(PARAM_INPUT_PROTOCOL, &mode);
    active_driver = (mode == RX_INPUT_MODE_CRSF) ? rx_crsf_driver() : rx_sbus_driver();
#else
    active_driver =
        (RX_DEFAULT_INPUT_MODE == RX_INPUT_MODE_CRSF) ? rx_crsf_driver() : rx_sbus_driver();
#endif

    active_driver->init();

    rx_queue = xQueueCreate(1, sizeof(RxFrame));

    /* Seed the queue before anything reads it. */
    rx_poll();

    xTaskCreate(rx_task, "rx", configMINIMAL_STACK_SIZE, NULL, TASK_PRIO_FLIGHT, NULL);
}

void rx_get_latest(RxFrame *out) {
    xQueuePeek(rx_queue, out, 0);
}
