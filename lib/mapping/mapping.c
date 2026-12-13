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

/* Each function input's channel is a per-vehicle setting (#72):
   pitch.mode.ch and pitch.target.ch (1-16, 0 = none), read at start,
   reboot-only. The defaults are for a board without settings and match
   params.c's: CH9 a three-position mode switch, CH12 the target slider.
   No mode channel runs OFF, so the target passes through. No target
   channel leaves Pitch without a value, and its output's failsafe
   applies (#99). */
#define MAPPING_CH_NONE 0U
#define MAPPING_CH_DEFAULT_PITCH_MODE 9U
#define MAPPING_CH_DEFAULT_PITCH_TARGET 12U

/* Log's record switch (#43): none by default; on above the middle of the
   channel's upper half, so a three-position switch's middle is off. */
#define MAPPING_LOG_ON_RAW (RX_CHANNEL_RAW_CENTER + (RX_CHANNEL_RAW_MAX - RX_CHANNEL_RAW_CENTER) / 2U)

static uint8_t pitchModeCh;
static uint8_t pitchTargetCh;
static uint8_t logRecordCh;

static uint8_t load_channel(uint32_t fallback, int paramId) {
    uint32_t value = fallback;
#if HELM_FEATURE_PARAMS_PERSIST
    param_get_u32((ParamId)paramId, &value);
#else
    (void)paramId;
#endif
    return (value >= 1U && value <= RX_MAX_CHANNELS) ? (uint8_t)value : MAPPING_CH_NONE;
}

/* The channel's range in thirds: OFF, LIMIT, ACTIVE. Checked on the bench
   (#34): the switch's 988/1500/2012 us read raw 172/992/1811, each far from
   a boundary. */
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

    /* Registers from its own task, as every module does. */
    /* Static: afroflight32's 384-byte stack had 4 bytes left (#91). */
    static MappingFrame fallback;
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

        /* Channels pass through whatever the status: each output applies its
           own failsafe (#66). */
        MappingFrame out;
        memcpy(out.channels, in.channels, sizeof(out.channels));
        out.status = in.status;

        /* Raw 0 on an assigned channel is the receiver's "no pulses", and
           is seen for a moment when a link returns (#66). Never live. */
        out.pitchValid = in.status == RX_STATUS_OK && pitchTargetCh != MAPPING_CH_NONE &&
                         in.channels[pitchTargetCh - 1U] != 0U &&
                         (pitchModeCh == MAPPING_CH_NONE || in.channels[pitchModeCh - 1U] != 0U);

        if (!out.pitchValid) {
            /* Pitch's failsafe is decided here (mapping.h). */
            out.pitchMode = PITCH_MODE_OFF;
            out.pitchTarget = RX_CHANNEL_RAW_CENTER;
        } else {
            out.pitchMode =
                pitchModeCh == MAPPING_CH_NONE ? PITCH_MODE_OFF : pitch_mode_from_raw(in.channels[pitchModeCh - 1U]);
            out.pitchTarget = in.channels[pitchTargetCh - 1U];
        }

        /* Log's failsafe: not valid, so the blackbox keeps logging as it
           is; a lost link doesn't stop a log. */
        out.logValid = in.status == RX_STATUS_OK && logRecordCh != MAPPING_CH_NONE &&
                       in.channels[logRecordCh - 1U] != 0U;
        out.logRecord = out.logValid && in.channels[logRecordCh - 1U] > MAPPING_LOG_ON_RAW;

        xQueueOverwrite(mapping_queue, &out);
        supervisor_kick(handle);
    }
}

void mapping_start(void) {
#if HELM_FEATURE_PARAMS_PERSIST
    pitchModeCh = load_channel(MAPPING_CH_DEFAULT_PITCH_MODE, PARAM_PITCH_MODE_CH);
    pitchTargetCh = load_channel(MAPPING_CH_DEFAULT_PITCH_TARGET, PARAM_PITCH_TARGET_CH);
    logRecordCh = load_channel(MAPPING_CH_NONE, PARAM_LOG_RECORD_CH);
#else
    pitchModeCh = load_channel(MAPPING_CH_DEFAULT_PITCH_MODE, 0);
    pitchTargetCh = load_channel(MAPPING_CH_DEFAULT_PITCH_TARGET, 0);
#endif

    mapping_queue = xQueueCreate(1, sizeof(MappingFrame));

    /* Seed the queue before anything reads it. */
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
