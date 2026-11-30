#include "rx.h"

#include <string.h>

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

/* Compile-time fallback (issue #6): also params.c's own factory default
   for PARAM_INPUT_MODE (issue #10), so both paths agree on what a board
   without a persisted override -- or without params-persist at all --
   boots into. */
#if HELM_RX_DEFAULT_PROTOCOL_SBUS && HELM_RX_DEFAULT_PROTOCOL_CRSF
#error "board_features.h must set exactly one of HELM_RX_DEFAULT_PROTOCOL_SBUS/_CRSF"
#elif HELM_RX_DEFAULT_PROTOCOL_CRSF
#define RX_DEFAULT_INPUT_MODE RX_INPUT_MODE_CRSF
#elif HELM_RX_DEFAULT_PROTOCOL_SBUS
#define RX_DEFAULT_INPUT_MODE RX_INPUT_MODE_SBUS
#else
#error "board_features.h must set exactly one of HELM_RX_DEFAULT_PROTOCOL_SBUS/_CRSF"
#endif

/* Module-level glue, not per-protocol -- binds whichever driver is
   active and forwards to it. See .docs/architecture/module-architecture.md's
   RX case study: which driver is active is a runtime pick, not a build-
   time one, so this file (unlike sbus.c/crsf.c) has no protocol of its
   own. */

/* RX runs when the active driver has a frame (#78), or after this long
   without one, so signal loss is still detected -- well inside sbus.c's
   42ms limit. Drivers without a wake (CRSF until #9, boards without an
   SBUS UART) run on the timeout alone. */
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
    static bool clear;   /* flag clear since clearSince */
    static bool settled; /* ...for RX_SETTLE_MS */
    static bool wasLive; /* settled at least once since frames started arriving */
    static TickType_t clearSince;
    static uint16_t receiverFailsafe[RX_MAX_CHANNELS];

    if (!frame->link) {
        clear = settled = wasLive = false;
        frame->status = RX_STATUS_FAILSAFE;
    } else if (frame->status == RX_STATUS_FAILSAFE) {
        clear = settled = false;
        memcpy(receiverFailsafe, frame->channels, sizeof(receiverFailsafe));
    } else {
        if (!clear) {
            clear = true;
            clearSince = xTaskGetTickCount();
        }
        if (!settled && (xTaskGetTickCount() - clearSince) >= pdMS_TO_TICKS(RX_SETTLE_MS)) {
            settled = wasLive = true;
        }
        if (!settled) {
            frame->status = RX_STATUS_FAILSAFE;
            if (wasLive) {
                /* Coming back from a receiver failsafe: keep its values
                   until the live ones can be trusted. */
                memcpy(frame->channels, receiverFailsafe, sizeof(receiverFailsafe));
            }
        }
    }
    frame->channels_valid = wasLive;
}

void rx_poll(void) {
    RxFrame frame;
    active_driver->poll(&frame);
    rx_settle(&frame);
    xQueueOverwrite(rx_queue, &frame);
}

static void rx_task(void *arg) {
    (void)arg;

    /* Registers from this task's own context, not rx_start() -- see
       supervisor_register()'s header comment: concurrent module tasks
       registering after the scheduler starts is exactly the race its
       critical section protects against. */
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
    /* Runtime pick: the persisted input.protocol param (issue #55),
       read once at container-start time -- not re-checked per poll,
       same "bind once, forward every tick" shape this module already
       had. Supersedes issue #10's PARAM_INPUT_MODE, which this file no
       longer reads -- #54 gave input its own .port/.protocol/.source
       triple (params.h), and #55 is the issue that makes it the real
       consumer, same encoding (RX_INPUT_MODE_SBUS/_CRSF below) so this
       board's default value is unchanged either way. PARAM_INPUT_MODE
       itself stays defined in params.h (never renumber/remove a
       ParamId, positional-storage rule) but is now vestigial -- nothing
       reads it. param_get_u32() only fails on an out-of-range id, which
       PARAM_INPUT_PROTOCOL never is, so mode's RX_DEFAULT_INPUT_MODE
       initializer is unreachable in practice, not a real fallback path;
       it's there so a future misuse of this pattern fails safe instead
       of reading uninitialized stack. */
    uint32_t mode = RX_DEFAULT_INPUT_MODE;
    param_get_u32(PARAM_INPUT_PROTOCOL, &mode);
    active_driver = (mode == RX_INPUT_MODE_CRSF) ? rx_crsf_driver() : rx_sbus_driver();
#else
    active_driver =
        (RX_DEFAULT_INPUT_MODE == RX_INPUT_MODE_CRSF) ? rx_crsf_driver() : rx_sbus_driver();
#endif

    active_driver->init();

    rx_queue = xQueueCreate(1, sizeof(RxFrame));

    /* Seed the queue before anything downstream can peek it -- a
       length-1 overwrite queue only holds a valid value once something
       has actually written to it once. */
    rx_poll();

    xTaskCreate(rx_task, "rx", configMINIMAL_STACK_SIZE, NULL, TASK_PRIO_FLIGHT, NULL);
}

void rx_get_latest(RxFrame *out) {
    xQueuePeek(rx_queue, out, 0);
}
