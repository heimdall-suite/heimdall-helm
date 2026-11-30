#include "mapping.h"

#include <string.h>
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "task_priorities.h"
#include "supervisor.h"
#include "pipeline.h"
#include "board_features.h"
#if HELM_FEATURE_PARAMS_PERSIST
#include "params.h"
#endif

/* Runs when RX has published (#78). */

/* Which channel drives each function input is a per-vehicle setting
   since #72: `pitch.mode.ch` / `pitch.target.ch` (1..16 = CH1..CH16,
   0 = not assigned). Read once in mapping_start() -- reboot-only, like
   output routing. MAPPING_CH_DEFAULT_* are the fallbacks for a board
   without a param store and match params.c's defaults (CH9 mode
   3-position switch, CH12 target slider: the bench transmitter setup
   #34 first hardcoded). An unassigned or out-of-range channel leaves the
   function in its failsafe state (mode OFF, target centered). */
#define MAPPING_CH_NONE 0U
#define MAPPING_CH_DEFAULT_PITCH_MODE 9U
#define MAPPING_CH_DEFAULT_PITCH_TARGET 12U

static uint8_t pitchModeCh;
static uint8_t pitchTargetCh;

static uint8_t load_channel(uint32_t fallback, int paramId) {
    uint32_t value = fallback;
#if HELM_FEATURE_PARAMS_PERSIST
    param_get_u32((ParamId)paramId, &value);
#else
    (void)paramId;
#endif
    return (value >= 1U && value <= RX_MAX_CHANNELS) ? (uint8_t)value : MAPPING_CH_NONE;
}

/* Raw-tick range/center is rx.h's RX_CHANNEL_RAW_MIN/MAX/CENTER now --
   promoted there (issue #36) since output.c needs the same center value
   for its own failsafe/reverse math, not kept as a private copy here.
   Bench-confirmed end to end (issue #34, matek_h743, live receiver
   bound) -- NOT which channel this happens to be wired to (that's the
   throwaway part, see above), but the raw-tick<->microsecond conversion
   and equal-thirds banding logic itself, against a genuine 3-position
   switch's real output: the Taranis's own display showed that switch's
   three positions as exactly 988/1500/2012us, and `diag mapping` read
   back raw 172/992/1811 -> OFF/LIMIT/ACTIVE for each position in turn,
   over the real USART6/PC7 SBUS wiring (board_features.h's own
   HELM_HAS_SBUS_UART comment) -- not just inferred from the
   transmitter's displayed values. Canonical min/center/max, not
   some arbitrary in-between value, so this equal-thirds banding classifies
   all three with wide margin regardless of exactly where the two
   boundaries fall. */
static PitchMode pitch_mode_from_raw(uint16_t raw) {
    uint16_t const span = RX_CHANNEL_RAW_MAX - RX_CHANNEL_RAW_MIN;
    uint16_t const lowBoundary = (uint16_t)(RX_CHANNEL_RAW_MIN + span / 3U);
    uint16_t const highBoundary = (uint16_t)(RX_CHANNEL_RAW_MIN + (span * 2U) / 3U);

    if (raw < lowBoundary) {
        return PITCH_MODE_OFF;
    }
    if (raw < highBoundary) {
        return PITCH_MODE_LIMIT;
    }
    return PITCH_MODE_ACTIVE;
}

static QueueHandle_t mapping_queue;

static void mapping_task(void *arg) {
    (void)arg;

    /* Registers from this task's own context, not mapping_start() -- see
       supervisor_register()'s header comment: concurrent module tasks
       registering after the scheduler starts is exactly the race its
       critical section protects against. */
    MappingFrame fallback = {0};
    fallback.status = RX_STATUS_FAILSAFE;
    fallback.pitchMode = PITCH_MODE_OFF;
    fallback.pitchTarget = RX_CHANNEL_RAW_CENTER;
    SupervisorHandle handle = supervisor_register("mapping", mapping_queue, &fallback,
                                                   sizeof(fallback),
                                                   pdMS_TO_TICKS(PIPELINE_SUPERVISOR_LIMIT_MS));

    for (;;) {
        pipeline_wait(PIPELINE_WAKE_TIMEOUT_MS);

        RxFrame in;
        rx_get_latest(&in);

        /* channels[] stays a straight passthrough copy regardless of
           status: in failsafe they are the receiver's own values, and
           channelsValid says whether output may use them (#66). */
        MappingFrame out;
        memcpy(out.channels, in.channels, sizeof(out.channels));
        out.status = in.status;
        out.channelsValid = in.channels_valid;

        /* Raw 0 on an assigned channel is the receiver's "no pulses", and
           is seen for a moment when a link returns (#66). Never live. */
        out.pitchValid = in.status == RX_STATUS_OK &&
                         (pitchModeCh == MAPPING_CH_NONE || in.channels[pitchModeCh - 1U] != 0U) &&
                         (pitchTargetCh == MAPPING_CH_NONE || in.channels[pitchTargetCh - 1U] != 0U);

        if (!out.pitchValid || pitchModeCh == MAPPING_CH_NONE || pitchTargetCh == MAPPING_CH_NONE) {
            /* Mode/target function failsafe substitution -- this stage's
               own job (mapping.h's header comment), unlike passthrough. */
            out.pitchMode = PITCH_MODE_OFF;
            out.pitchTarget = RX_CHANNEL_RAW_CENTER;
        } else {
            out.pitchMode = pitch_mode_from_raw(in.channels[pitchModeCh - 1U]);
            out.pitchTarget = in.channels[pitchTargetCh - 1U];
        }

        xQueueOverwrite(mapping_queue, &out);
        supervisor_kick(handle);
    }
}

void mapping_start(void) {
#if HELM_FEATURE_PARAMS_PERSIST
    pitchModeCh = load_channel(MAPPING_CH_DEFAULT_PITCH_MODE, PARAM_PITCH_MODE_CH);
    pitchTargetCh = load_channel(MAPPING_CH_DEFAULT_PITCH_TARGET, PARAM_PITCH_TARGET_CH);
#else
    pitchModeCh = load_channel(MAPPING_CH_DEFAULT_PITCH_MODE, 0);
    pitchTargetCh = load_channel(MAPPING_CH_DEFAULT_PITCH_TARGET, 0);
#endif

    mapping_queue = xQueueCreate(1, sizeof(MappingFrame));

    /* Seed the queue before anything downstream can peek it -- a
       length-1 overwrite queue only holds a valid value once something
       has actually written to it once. */
    MappingFrame initial = {0};
    initial.status = RX_STATUS_FAILSAFE;
    initial.pitchMode = PITCH_MODE_OFF;
    initial.pitchTarget = RX_CHANNEL_RAW_CENTER;
    xQueueOverwrite(mapping_queue, &initial);

    TaskHandle_t task = NULL;
    xTaskCreate(mapping_task, "mapping", configMINIMAL_STACK_SIZE, NULL,
                TASK_PRIO_FLIGHT, &task);
    pipeline_register(PIPELINE_STAGE_MAPPING, task);
}

void mapping_get_latest(MappingFrame *out) {
    xQueuePeek(mapping_queue, out, 0);
}
