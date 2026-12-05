#include "output.h"

#include <stdbool.h>
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "task_priorities.h"
#include "supervisor.h"
#include "pipeline.h"
#include "mapping.h"
#include "control.h"
#include "params.h"

/* Every output's defaults (source, trim, failsafe) are the settings
   store's, in params.c's table (#106): one place, read through
   param_get_u32() whether or not anything was ever saved. */
#if !HELM_FEATURE_PARAMS_PERSIST
#error "output.c reads its settings from lib/params (#106)"
#endif
_Static_assert(HELM_SERVO_COUNT <= HELM_PARAMS_MAX_OUTPUT_SLOTS,
               "a board with more outputs needs more out<N> settings in params.c");

/* Runs when Control has published (#78). */

/* Standard hobby servo center, microseconds: where passthrough puts the
   receiver's center tick. */
#define OUTPUT_SERVO_CENTER_US 1500U

/* An output's source (#72): 0 off (no pulses), 1..16 CH1..CH16, 32+ a
   function. */
#define OUTPUT_SRC_OFF PARAM_SRC_OFF
#define OUTPUT_SRC_CHANNEL_FIRST PARAM_SRC_CHANNEL_FIRST
#define OUTPUT_SRC_CHANNEL_LAST PARAM_SRC_CHANNEL_LAST
#define OUTPUT_SRC_PITCH PARAM_SRC_PITCH
#define OUTPUT_SRC_TEST PARAM_SRC_TEST /* bench-only (#79), unknown to normal builds */
_Static_assert(PARAM_SRC_CHANNEL_LAST == RX_MAX_CHANNELS, "one passthrough source per receiver channel");

static bool src_is_channel(uint8_t src) {
    return src >= OUTPUT_SRC_CHANNEL_FIRST && src <= OUTPUT_SRC_CHANNEL_LAST;
}

/* `out<N>.fs` (#66). */
#define OUTPUT_FS_HOLD PARAM_FS_HOLD /* last position; no pulses before the first */
#define OUTPUT_FS_NO_PULSE PARAM_FS_NO_PULSE
#define OUTPUT_FS_VALUE PARAM_FS_VALUE /* out<N>.fs_value us, sent from boot */

/* Silkscreen labels, from the board (board_features.h). */
static const char *const slotNames[] = HELM_OUTPUT_NAMES;

/* Trim and failsafe per output, from the settings (#39, #66). Re-read
   every pass, so a change from the CLI or the radio applies at once. Not
   called "calibration": that word is kept for sensors. */
typedef struct {
    uint16_t min;
    uint16_t center;
    uint16_t max;
    bool reversed;
    uint8_t fs; /* OUTPUT_FS_* */
    uint16_t fsValue;
} OutputSlotTrim;

static OutputSlotTrim slotTrim[HELM_SERVO_COUNT];

static uint16_t setting_u16(ParamId id) {
    uint32_t value = 0U;
    param_get_u32(id, &value);
    return (uint16_t)value;
}

static void load_slot_trim(void) {
    for (uint8_t i = 0; i < HELM_SERVO_COUNT; i++) {
        slotTrim[i].min = setting_u16(param_output_slot_id(i, PARAM_OUTPUT_FIELD_MIN));
        slotTrim[i].center = setting_u16(param_output_slot_id(i, PARAM_OUTPUT_FIELD_CENTER));
        slotTrim[i].max = setting_u16(param_output_slot_id(i, PARAM_OUTPUT_FIELD_MAX));
        slotTrim[i].reversed = setting_u16(param_output_slot_id(i, PARAM_OUTPUT_FIELD_REVERSED)) != 0U;
        slotTrim[i].fs = (uint8_t)setting_u16(param_output_fs_id(i));
        slotTrim[i].fsValue = setting_u16(param_output_fs_value_id(i));
    }
}

/* Each output's source for this boot (#72). Reboot-only: rerouting while
   running could jerk a servo. A stored value that isn't a known source
   (only possible from a corrupt record) turns the output off. */
static uint8_t slotSrc[HELM_SERVO_COUNT];

static void load_slot_src(void) {
    for (uint8_t i = 0; i < HELM_SERVO_COUNT; i++) {
        uint32_t value = OUTPUT_SRC_OFF;
        param_get_u32(param_output_src_id(i), &value);
        bool known = value == OUTPUT_SRC_OFF || value == OUTPUT_SRC_PITCH || src_is_channel((uint8_t)value);
#if HELM_FEATURE_TEST_FUNCTION
        known = known || value == OUTPUT_SRC_TEST;
#endif
        slotSrc[i] = (known && value <= 0xFFU) ? (uint8_t)value : OUTPUT_SRC_OFF;
    }
}

static QueueHandle_t output_queue;

/* Last pulse each output actually sent, for OUTPUT_FS_HOLD: the scaled,
   reversed value, so hold repeats the real last position. 0 (no pulses)
   until the output has had a valid value since boot (#80). */
static uint16_t lastGoodValue[HELM_SERVO_COUNT];

/* Two straight segments, min->center and center->max, so the center can be
   trimmed without keeping min and max symmetric around it. Integer math
   (afroflight32 has no FPU). A zero-length half returns that end's
   output instead of dividing by zero. */
static uint16_t scale_slot(int32_t raw, int32_t srcMin, int32_t srcCenter, int32_t srcMax, int32_t dstMin,
                            int32_t dstCenter, int32_t dstMax) {
    if (raw <= srcCenter) {
        int32_t const srcSpan = srcCenter - srcMin;
        if (srcSpan == 0) {
            return (uint16_t)dstMin;
        }
        return (uint16_t)(dstMin + ((raw - srcMin) * (dstCenter - dstMin)) / srcSpan);
    }

    int32_t const srcSpan = srcMax - srcCenter;
    if (srcSpan == 0) {
        return (uint16_t)dstMax;
    }
    return (uint16_t)(dstCenter + ((raw - srcCenter) * (dstMax - dstCenter)) / srcSpan);
}

/* Electrical limit for passthrough, the same 500-2500 us as params.h's
   trim limits. Full SBUS (880-2159 us) is inside it; this only catches a
   corrupt raw value. */
#define OUTPUT_PASSTHROUGH_ABS_MIN_US 500
#define OUTPUT_PASSTHROUGH_ABS_MAX_US 2500
_Static_assert(OUTPUT_PASSTHROUGH_ABS_MIN_US == PARAM_OUTPUT_PULSE_MIN_US &&
                   OUTPUT_PASSTHROUGH_ABS_MAX_US == PARAM_OUTPUT_PULSE_MAX_US,
               "passthrough guard must match params.h's trim limits");

/* Receiver ticks to microseconds, the SBUS/CRSF convention EdgeTX and
   Betaflight use: us = 1500 + (raw - 992) * 5/8. Linear over the whole raw
   range, so a transmitter's extended endpoints pass through. */
static uint16_t passthrough_us(uint16_t raw) {
    int32_t us = OUTPUT_SERVO_CENTER_US + (((int32_t)raw - (int32_t)RX_CHANNEL_RAW_CENTER) * 5) / 8;
    if (us < OUTPUT_PASSTHROUGH_ABS_MIN_US) {
        us = OUTPUT_PASSTHROUGH_ABS_MIN_US;
    } else if (us > OUTPUT_PASSTHROUGH_ABS_MAX_US) {
        us = OUTPUT_PASSTHROUGH_ABS_MAX_US;
    }
    return (uint16_t)us;
}

/* Keeps a function output within min..max (#47), also when the center
   has been set outside them. Works whichever way round min and max are. */
static uint16_t clamp_to_travel(const OutputSlotTrim *trim, uint16_t value) {
    uint16_t const lo = trim->min < trim->max ? trim->min : trim->max;
    uint16_t const hi = trim->min < trim->max ? trim->max : trim->min;
    if (value < lo) {
        return lo;
    }
    if (value > hi) {
        return hi;
    }
    return value;
}

/* One output's pulse: off, its failsafe when the source has nothing valid,
   the channel as it is, or the function value scaled through the trim. A
   failsafe value is a literal position: not scaled or reversed, but kept
   within travel on a function output. Records the pulse for HOLD. */
static uint16_t resolve_slot(uint8_t slot, bool sourceValid, uint16_t rawValue) {
    const OutputSlotTrim *trim = &slotTrim[slot];

    /* Off (#72): no pulses, so a servo goes limp and an ESC sees signal loss.
       Nothing to fail over from. */
    if (slotSrc[slot] == OUTPUT_SRC_OFF) {
        return 0U;
    }

    if (!sourceValid) {
        switch (trim->fs) {
        case OUTPUT_FS_VALUE:
            return src_is_channel(slotSrc[slot]) ? trim->fsValue : clamp_to_travel(trim, trim->fsValue);
        case OUTPUT_FS_HOLD:
            return lastGoodValue[slot];
        default:
            return 0U;
        }
    }

    /* Passthrough is pure (owner's rule, 2026-10-14): no trim, no reverse.
       Endpoints, reverse and expo for throttle, rudder and pipe live in the
       transmitter. Only failsafe and the electrical limit apply. */
    if (src_is_channel(slotSrc[slot])) {
        uint16_t const pulse = passthrough_us(rawValue);
        lastGoodValue[slot] = pulse;
        return pulse;
    }

    /* A function emits receiver-range values (Pitch does so far), so its
       source range is the receiver's. */
    uint16_t const srcMin = RX_CHANNEL_RAW_MIN;
    uint16_t const srcCenter = RX_CHANNEL_RAW_CENTER;
    uint16_t const srcMax = RX_CHANNEL_RAW_MAX;

    /* Reverse maps source min to output max and the other way round, so the
       center stays where it's set. Mirroring around the midpoint instead put
       an asymmetric center 100 us away from its failsafe (bench 2026-10-13). */
    /* Clamp the input first (#47): outside its range the scaling would go past
       the endpoint (bench: 2115 us on a 2000 us max). */
    if (rawValue < srcMin) {
        rawValue = srcMin;
    } else if (rawValue > srcMax) {
        rawValue = srcMax;
    }

    uint16_t finalValue =
        trim->reversed ? scale_slot(rawValue, srcMin, srcCenter, srcMax, trim->max, trim->center, trim->min)
                       : scale_slot(rawValue, srcMin, srcCenter, srcMax, trim->min, trim->center, trim->max);

    finalValue = clamp_to_travel(trim, finalValue);

    lastGoodValue[slot] = finalValue;
    return finalValue;
}

static void output_task(void *arg) {
    (void)arg;

    OutputFrame fallback = {0};
    fallback.status = RX_STATUS_FAILSAFE;
    SupervisorHandle handle = supervisor_register("output", output_queue, &fallback,
                                                   sizeof(fallback),
                                                   pdMS_TO_TICKS(PIPELINE_SUPERVISOR_LIMIT_MS));
    /* The supervisor's fallback would be no pulses everywhere; resetting lets
       each output's own failsafe apply instead (#66). */
    supervisor_set_reset_on_wedge(handle);

    for (;;) {
        pipeline_wait(PIPELINE_WAKE_TIMEOUT_MS);

        /* Trim is re-read every pass, so a `param set` or a radio push applies at
           once. Cheap: it reads the settings' RAM copy, never flash. */
        load_slot_trim();

        MappingFrame mapping;
        mapping_get_latest(&mapping);
        ControlFrame control;
        control_get_latest(&control);

        OutputFrame out;
        out.status = mapping.status;

        for (uint8_t i = 0; i < HELM_SERVO_COUNT; i++) {
            bool sourceValid;
            uint16_t rawValue;

            if (slotSrc[i] == OUTPUT_SRC_PITCH) {
                sourceValid = control.pitchActive;
                rawValue = control.pitchOutput;
#if HELM_FEATURE_TEST_FUNCTION
            } else if (slotSrc[i] == OUTPUT_SRC_TEST) {
                sourceValid = control.testActive;
                rawValue = control.testOutput;
#endif
            } else if (src_is_channel(slotSrc[i])) {
                rawValue = mapping.channels[slotSrc[i] - OUTPUT_SRC_CHANNEL_FIRST];
                /* Raw 0 is never live, see mapping.c (#66). */
                sourceValid = (mapping.status == RX_STATUS_OK && rawValue != 0U);
            } else {
                sourceValid = false; /* off -- resolve_slot() returns 0 first */
                rawValue = 0U;
            }

            out.servos[i] = resolve_slot(i, sourceValid, rawValue);
        }

        xQueueOverwrite(output_queue, &out);
        supervisor_kick(handle);
        pipeline_wake(PIPELINE_STAGE_SERVO);
    }
}

void output_start(void) {
    load_slot_trim();
    load_slot_src();

    output_queue = xQueueCreate(1, sizeof(OutputFrame));

    /* Seed the queue before anything reads it, through the same path as at
       run time (no valid source yet). */
    OutputFrame initial = {0};
    initial.status = RX_STATUS_FAILSAFE;
    for (uint8_t i = 0; i < HELM_SERVO_COUNT; i++) {
        /* No pulses until an output has had a real value (#80): HOLD has nothing
           to hold, and center is half throttle on a one-way ESC. A failsafe
           value goes out at once. */
        lastGoodValue[i] = 0U;
        initial.servos[i] = resolve_slot(i, false, 0);
    }
    xQueueOverwrite(output_queue, &initial);

    TaskHandle_t task = NULL;
    xTaskCreate(output_task, "output", configMINIMAL_STACK_SIZE, NULL,
                TASK_PRIO_FLIGHT, &task);
    pipeline_register(PIPELINE_STAGE_OUTPUT, task);
}

void output_get_latest(OutputFrame *out) {
    xQueuePeek(output_queue, out, 0);
}

bool output_slot_info(uint8_t slot, OutputSlotInfo *out) {
    if (slot >= HELM_SERVO_COUNT) {
        return false;
    }
    uint8_t const src = slotSrc[slot];
    out->label = slotNames[slot];
    out->isPassthrough = src_is_channel(src);
    out->channelIndex = out->isPassthrough ? (uint8_t)(src - OUTPUT_SRC_CHANNEL_FIRST) : 0U;
    out->function = out->isPassthrough ? NULL : (src == OUTPUT_SRC_PITCH ? "pitch" : "off");
#if HELM_FEATURE_TEST_FUNCTION
    if (src == OUTPUT_SRC_TEST) {
        out->function = "test";
    }
#endif
    return true;
}
