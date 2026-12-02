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
#if HELM_FEATURE_PARAMS_PERSIST
#include "params.h"
#endif

/* Runs when Control has published (#78). */

/* Standard hobby servo range, microseconds: what servo.c writes to its
   timers. */
#define OUTPUT_SERVO_MIN_US 1000U
#define OUTPUT_SERVO_CENTER_US 1500U
#define OUTPUT_SERVO_MAX_US 2000U

/* An output's source (#72), the same numbers as params.h's PARAM_SRC_*
   (kept here because lib/params isn't built on every board): 0 off (no
   pulses), 1..16 CH1..CH16, 32+ a function. */
#define OUTPUT_SRC_OFF 0U
#define OUTPUT_SRC_CHANNEL_FIRST 1U
#define OUTPUT_SRC_CHANNEL_LAST RX_MAX_CHANNELS
#define OUTPUT_SRC_PITCH 32U
#define OUTPUT_SRC_TEST 33U /* bench-only (#79), unknown to normal builds */
#if HELM_FEATURE_PARAMS_PERSIST
_Static_assert(OUTPUT_SRC_OFF == PARAM_SRC_OFF && OUTPUT_SRC_CHANNEL_FIRST == PARAM_SRC_CHANNEL_FIRST &&
                   OUTPUT_SRC_CHANNEL_LAST == PARAM_SRC_CHANNEL_LAST && OUTPUT_SRC_PITCH == PARAM_SRC_PITCH &&
                   OUTPUT_SRC_TEST == PARAM_SRC_TEST,
               "output.c's source encoding must match params.h's PARAM_SRC_*");
#endif

static bool src_is_channel(uint8_t src) {
    return src >= OUTPUT_SRC_CHANNEL_FIRST && src <= OUTPUT_SRC_CHANNEL_LAST;
}

/* `out<N>.fs` (#66), the same numbers as params.h's PARAM_FS_*. */
#define OUTPUT_FS_HOLD 0U     /* last position; no pulses before the first */
#define OUTPUT_FS_NO_PULSE 1U
#define OUTPUT_FS_VALUE 2U    /* out<N>.fs_value us, sent from boot */
#if HELM_FEATURE_PARAMS_PERSIST
_Static_assert(OUTPUT_FS_HOLD == PARAM_FS_HOLD && OUTPUT_FS_NO_PULSE == PARAM_FS_NO_PULSE &&
                   OUTPUT_FS_VALUE == PARAM_FS_VALUE,
               "output.c's failsafe encoding must match params.h's PARAM_FS_*");
#endif

/* Per-output board facts. Nothing outside this file needs them. */
typedef struct {
    const char *name;
    /* Source without a settings store; params.c's default matches it. */
    uint8_t defaultSrc;

    /* Source range of a function output, if not the receiver's 172/992/1811.
       Unused so far: Pitch still emits receiver-range values. */
    bool hasSourceRangeOverride;
    uint16_t sourceMin;
    uint16_t sourceCenter;
    uint16_t sourceMax;

    /* Default trim of a function output. Since #39 the settings override
       it; see slotTrim[]. */
    uint16_t outputMin;
    uint16_t outputCenter;
    uint16_t outputMax;

    bool reversed;
} OutputSlotConfig;

/* Default source per output, matching params.c: slot 1 is Pitch, the rest
   pass through their own channel number. Slot 0's reverse and 1550 center
   are an old bench fixture with no effect: passthrough ignores trim
   (#106). Per chip family until board facts move to boards/ (#105). */
/* Names are the silkscreen labels. matek_h743's S1/S2 and S11/S12 aren't
   driven by Helm. */
#if defined(STM32H7)
static const OutputSlotConfig slotConfigs[HELM_SERVO_COUNT] = {
    {.name = "S3",
     .defaultSrc = 1U, /* CH1 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = 1550,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .reversed = true},
    {.name = "S4",
     .defaultSrc = OUTPUT_SRC_PITCH,
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US},
    {.name = "S5",
     .defaultSrc = 3U, /* CH3 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US},
    {.name = "S6",
     .defaultSrc = 4U, /* CH4 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US},
    {.name = "S7",
     .defaultSrc = 5U, /* CH5 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US},
    {.name = "S8",
     .defaultSrc = 6U, /* CH6 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US},
    {.name = "S9",
     .defaultSrc = 7U, /* CH7 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US},
    {.name = "S10",
     .defaultSrc = 8U, /* CH8 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US},
};
#elif defined(STM32F1)
static const OutputSlotConfig slotConfigs[HELM_SERVO_COUNT] = {
    {.name = "OUT1",
     .defaultSrc = 1U, /* CH1 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = 1550,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .reversed = true},
    {.name = "OUT2",
     .defaultSrc = OUTPUT_SRC_PITCH,
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US},
    {.name = "OUT3",
     .defaultSrc = 3U, /* CH3 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US},
    {.name = "OUT4",
     .defaultSrc = 4U, /* CH4 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US},
    {.name = "OUT5",
     .defaultSrc = 5U, /* CH5 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US},
    {.name = "OUT6",
     .defaultSrc = 6U, /* CH6 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US},
};
#else
#error "output.c needs a slotConfigs[] table for this chip family -- see matek_h743/afroflight32's own for the shape"
#endif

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

static void load_slot_trim(void) {
    for (uint8_t i = 0; i < HELM_SERVO_COUNT; i++) {
#if HELM_FEATURE_PARAMS_PERSIST
        uint32_t value;

        value = slotConfigs[i].outputMin;
        param_get_u32(param_output_slot_id(i, PARAM_OUTPUT_FIELD_MIN), &value);
        slotTrim[i].min = (uint16_t)value;

        value = slotConfigs[i].outputCenter;
        param_get_u32(param_output_slot_id(i, PARAM_OUTPUT_FIELD_CENTER), &value);
        slotTrim[i].center = (uint16_t)value;

        value = slotConfigs[i].outputMax;
        param_get_u32(param_output_slot_id(i, PARAM_OUTPUT_FIELD_MAX), &value);
        slotTrim[i].max = (uint16_t)value;

        value = slotConfigs[i].reversed ? 1U : 0U;
        param_get_u32(param_output_slot_id(i, PARAM_OUTPUT_FIELD_REVERSED), &value);
        slotTrim[i].reversed = (value != 0U);

        value = OUTPUT_FS_HOLD;
        param_get_u32(param_output_fs_id(i), &value);
        slotTrim[i].fs = (uint8_t)value;

        value = OUTPUT_SERVO_CENTER_US;
        param_get_u32(param_output_fs_value_id(i), &value);
        slotTrim[i].fsValue = (uint16_t)value;
#else
        slotTrim[i].min = slotConfigs[i].outputMin;
        slotTrim[i].center = slotConfigs[i].outputCenter;
        slotTrim[i].max = slotConfigs[i].outputMax;
        slotTrim[i].reversed = slotConfigs[i].reversed;
        slotTrim[i].fs = OUTPUT_FS_HOLD;
        slotTrim[i].fsValue = OUTPUT_SERVO_CENTER_US;
#endif
    }
}

/* Each output's source for this boot (#72). Reboot-only: rerouting while
   running could jerk a servo. A stored value that isn't a known source
   (only possible from a corrupt record) turns the output off. */
static uint8_t slotSrc[HELM_SERVO_COUNT];

static void load_slot_src(void) {
    for (uint8_t i = 0; i < HELM_SERVO_COUNT; i++) {
        uint32_t value = slotConfigs[i].defaultSrc;
#if HELM_FEATURE_PARAMS_PERSIST
        param_get_u32(param_output_src_id(i), &value);
#endif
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
#if HELM_FEATURE_PARAMS_PERSIST
_Static_assert(OUTPUT_PASSTHROUGH_ABS_MIN_US == PARAM_OUTPUT_PULSE_MIN_US &&
                   OUTPUT_PASSTHROUGH_ABS_MAX_US == PARAM_OUTPUT_PULSE_MAX_US,
               "passthrough guard must match params.h's trim limits");
#endif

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
    const OutputSlotConfig *cfg = &slotConfigs[slot];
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

    uint16_t srcMin = RX_CHANNEL_RAW_MIN;
    uint16_t srcCenter = RX_CHANNEL_RAW_CENTER;
    uint16_t srcMax = RX_CHANNEL_RAW_MAX;
    if (cfg->hasSourceRangeOverride) {
        srcMin = cfg->sourceMin;
        srcCenter = cfg->sourceCenter;
        srcMax = cfg->sourceMax;
    }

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
    out->label = slotConfigs[slot].name;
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
