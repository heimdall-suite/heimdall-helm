#include "output.h"

#include <stdbool.h>
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "supervisor.h"
#include "mapping.h"
#include "control.h"
#if HELM_FEATURE_PARAMS_PERSIST
#include "params.h"
#endif

/* See mapping.c's own comment -- same placeholder-period-and-priority
   reasoning applies to every stage in this chain (issue #7). */
#define OUTPUT_TASK_PERIOD_MS 20
#define OUTPUT_TASK_PRIORITY 1

/* Real per-servo physical units (issue #31): standard hobby PWM servo
   range, microseconds, ready to write into servo.c's own timer CCR
   registers with no further conversion -- servo.c's own SERVO_PWM_
   SAFE_CENTER_US matches OUTPUT_SERVO_CENTER_US here deliberately.
   Replaces the placeholder raw-tick-like convention every output range
   used before this issue (output.h's own comment already flagged this
   as deferred to #31). */
#define OUTPUT_SERVO_MIN_US 1000U
#define OUTPUT_SERVO_CENTER_US 1500U
#define OUTPUT_SERVO_MAX_US 2000U

/* What drives a slot (#72) -- the same numbers as params.h's PARAM_SRC_*
   (`out<N>.src`), kept local because lib/params isn't built on every
   board: 0 = off (no pulses), 1..16 = passthrough CH1..CH16, 32+ = a
   function. */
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

typedef enum {
    OUTPUT_FAILSAFE_HOLD,
    OUTPUT_FAILSAFE_FIXED,
} OutputFailsafePolicy;

/* Per-slot config -- private to this file (output.h's own comment: the
   servo driver, and everything upstream, doesn't need to know any of
   this). */
typedef struct {
    const char *name;
    /* Source used when this board has no param store; with one, the
       `out<N>.src` param decides (#72) and its default in params.c
       matches this. */
    uint8_t defaultSrc;

    /* Issue #37 -- optional, only meaningful/used when source is a
       function (not a passthrough channel, whose source range is
       always RX_CHANNEL_RAW_MIN/CENTER/MAX -- an override here would be
       meaningless and is ignored). Lets a future function with a
       genuinely different native output range declare it, instead of
       being silently misread as RX ticks. Unset for every slot in this
       pass -- control.c's Pitch loop still genuinely emits
       RX_CHANNEL_RAW-range values (its own placeholder body just passes
       pitchTarget through), so it correctly falls back to that same
       default rather than needing an override yet. */
    bool hasSourceRangeOverride;
    uint16_t sourceMin;
    uint16_t sourceCenter;
    uint16_t sourceMax;

    /* This slot's own physical endpoint/subtrim trim (issue #37)
       -- always used, regardless of source. scale_slot() below maps
       sourceMin/Center/Max onto these three points as two independent
       linear segments (real RC endpoint+subtrim convention: trimming
       the center doesn't require min/max to stay symmetric around it),
       not one straight line across the whole span. Placeholder units --
       same raw-tick-like convention every other stage uses until #31
       decides real per-servo physical units. */
    uint16_t outputMin;
    uint16_t outputCenter;
    uint16_t outputMax;

    bool reversed;

    OutputFailsafePolicy failsafePolicy;
    /* Only meaningful when failsafePolicy == OUTPUT_FAILSAFE_FIXED -- a
       literal physical position in THIS slot's own output range (issue
       #37), applied with no scaling or reverse at all. FIXED means "snap
       to this known-safe physical spot," not "as if the source read this
       value." */
    uint16_t failsafeFixedValue;
} OutputSlotConfig;

/* Per-slot board facts (issue #36/#37/#31). Which source drives each
   slot is the `out<N>.src` param since #72 -- defaultSrc here is only
   the no-param-store fallback, and matches params.c's defaults: slot 1
   is Pitch, every other slot passes through its same-numbered channel.
   Every slot's output range is the standard hobby-servo
   1000/1500/2000us endpoint+center (issue #31 -- real physical units
   now that a real PWM driver exists to receive them, not the placeholder
   raw-tick-like convention #36/#37 used before this). Slot 0's
   reversed + 1000/1550/2000 values are a #37 bench fixture from before
   passthrough became pure passthrough (2026-10-14) -- inert now, since
   passthrough slots ignore outputMin/Center/Max/reversed entirely
   (resolve_slot()). Its FIXED 1550 failsafe still applies: failsafe is
   the one thing the transmitter can't handle for a passthrough channel.

   Per-board table, not one shared array -- HELM_SERVO_COUNT differs
   (board_features.h), and output.c is a single shared file (no
   lib_ignore/custom_helm_output chip-style split, since the difference
   between boards here is just a data table, not different logic) --
   same `#if defined(STM32H7)` chip-family branching src/main.c already
   uses for its own per-family HAL include. */
/* Slot names are the board's REAL physical silkscreen labels (S3-S10),
   NOT a generic S1-S8 index -- this board has no S1/S2 servo pads at
   all (see servo.c's own padConfigs[] comment: "Output3 (PA0/TIM5_CH1)
   is bench-confirmed..."). An earlier pass of this table used S1-S8,
   which matched nothing on the physical board and cost real bench time
   chasing a "no PWM signal" that was actually a probe on a nonexistent
   pad -- exactly the "wrong pairing hidden behind a table nothing
   double-checks against the datasheet" failure mode this project's own
   servo.c comments already warn about, just one level up from where
   that warning was originally aimed. */
#if defined(STM32H7)
static const OutputSlotConfig slotConfigs[HELM_SERVO_COUNT] = {
    {.name = "S3",
     .defaultSrc = 1U, /* CH1 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = 1550,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .reversed = true,
     .failsafePolicy = OUTPUT_FAILSAFE_FIXED,
     .failsafeFixedValue = 1550},
    {.name = "S4",
     .defaultSrc = OUTPUT_SRC_PITCH,
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .failsafePolicy = OUTPUT_FAILSAFE_HOLD},
    {.name = "S5",
     .defaultSrc = 3U, /* CH3 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .failsafePolicy = OUTPUT_FAILSAFE_HOLD},
    {.name = "S6",
     .defaultSrc = 4U, /* CH4 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .failsafePolicy = OUTPUT_FAILSAFE_HOLD},
    {.name = "S7",
     .defaultSrc = 5U, /* CH5 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .failsafePolicy = OUTPUT_FAILSAFE_HOLD},
    {.name = "S8",
     .defaultSrc = 6U, /* CH6 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .failsafePolicy = OUTPUT_FAILSAFE_HOLD},
    {.name = "S9",
     .defaultSrc = 7U, /* CH7 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .failsafePolicy = OUTPUT_FAILSAFE_HOLD},
    {.name = "S10",
     .defaultSrc = 8U, /* CH8 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .failsafePolicy = OUTPUT_FAILSAFE_HOLD},
};
#elif defined(STM32F1)
static const OutputSlotConfig slotConfigs[HELM_SERVO_COUNT] = {
    {.name = "OUT1",
     .defaultSrc = 1U, /* CH1 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = 1550,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .reversed = true,
     .failsafePolicy = OUTPUT_FAILSAFE_FIXED,
     .failsafeFixedValue = 1550},
    {.name = "OUT2",
     .defaultSrc = OUTPUT_SRC_PITCH,
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .failsafePolicy = OUTPUT_FAILSAFE_HOLD},
    {.name = "OUT3",
     .defaultSrc = 3U, /* CH3 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .failsafePolicy = OUTPUT_FAILSAFE_HOLD},
    {.name = "OUT4",
     .defaultSrc = 4U, /* CH4 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .failsafePolicy = OUTPUT_FAILSAFE_HOLD},
    {.name = "OUT5",
     .defaultSrc = 5U, /* CH5 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .failsafePolicy = OUTPUT_FAILSAFE_HOLD},
    {.name = "OUT6",
     .defaultSrc = 6U, /* CH6 */
     .outputMin = OUTPUT_SERVO_MIN_US,
     .outputCenter = OUTPUT_SERVO_CENTER_US,
     .outputMax = OUTPUT_SERVO_MAX_US,
     .failsafePolicy = OUTPUT_FAILSAFE_HOLD},
};
#else
#error "output.c needs a slotConfigs[] table for this chip family -- see matek_h743/afroflight32's own for the shape"
#endif

/* Issue #39 -- per-slot endpoint/subtrim/reverse, formerly read straight
   out of slotConfigs[] above, now a separate runtime-populated cache
   read from the persisted param store instead (params.h's
   param_output_slot_id(), slot index == this array's own index, matches
   slotConfigs[]'s). slotConfigs[] itself keeps every OTHER field
   (name/defaultSrc/failsafePolicy/failsafeFixedValue/
   hasSourceRangeOverride/sourceMin/Center/Max) as compile-time facts --
   those are board wiring, not something a CLI/radio operator should be
   able to change trackside, unlike a slot's physical-servo trim (issue
   #39's own scoping) -- deliberately not called "calibration" anywhere
   in this codebase: that word is reserved for a sensor's own
   offset/gain fit against a reference (bmp280.c/dps310.c's factory
   coefficients, battery.c's divider scale), a different concept from
   mapping an already-correct input onto a servo's physical travel.
   Populated once in output_start(), before anything downstream can read
   it (same "seed before scheduler starts" discipline lastGoodValue[]
   itself already follows) -- resolve_slot() never reads flash directly,
   matching every other params consumer in this codebase (servo.c's own
   servoPeriodUs). */
typedef struct {
    uint16_t min;
    uint16_t center;
    uint16_t max;
    bool reversed;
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
#else
        /* No persisted store on this board -- fall back to the
           compile-time table directly, same "compile-time-safe
           fallback" shape servo.c's own servoPeriodUs uses. */
        slotTrim[i].min = slotConfigs[i].outputMin;
        slotTrim[i].center = slotConfigs[i].outputCenter;
        slotTrim[i].max = slotConfigs[i].outputMax;
        slotTrim[i].reversed = slotConfigs[i].reversed;
#endif
    }
}

/* Issue #72 -- each slot's source for this boot, read once in
   output_start() (reboot-only: re-routing mid-run could jerk a servo).
   An out-of-range stored value (only possible from a corrupt or
   hand-edited record -- the param's own choices reject it) falls back to
   off rather than reading a channel that doesn't exist. */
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

/* Per-slot memory for OUTPUT_FAILSAFE_HOLD (issue #37) -- the final,
   post-scale-and-reverse physical value this slot last actually wrote
   out, NOT the pre-scale raw source value (#36's own original
   implementation) -- "hold" means "repeat the last real physical
   position," which only the post-scale value actually represents once
   slots have their own real endpoints. Seeded to each slot's own
   outputCenter at start (output_start()), same "safe centered default
   until a real value exists" reasoning mapping.c's own failsafe setpoint
   uses. */
static uint16_t lastGoodValue[HELM_SERVO_COUNT];

/* Piecewise linear scale (issue #37): sourceMin->outputMin,
   sourceCenter->outputCenter, sourceMax->outputMax, as two independent
   segments -- real RC endpoint+subtrim convention, not one straight line
   across the whole span, so trimming the center doesn't require min/max
   to stay symmetric around it. Integer math throughout (this project's
   established style -- see e.g. diag_baro()/diag_telemetry()'s own
   "avoid %f" comments -- and afroflight32 has no hardware FPU to begin
   with). A degenerate half-span (sourceCenter == sourceMin or ==
   sourceMax, a misconfigured table) falls back to that segment's own
   output endpoint rather than dividing by zero. */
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

/* Absolute electrical guard for passthrough slots -- same 500-2500us as
   params.h's PARAM_OUTPUT_PULSE_MIN/MAX_US (kept local: lib/params isn't
   built on every board). Full SBUS (0-2047 -> 880-2159us) is already
   inside it; this only catches a corrupt raw value. */
#define OUTPUT_PASSTHROUGH_ABS_MIN_US 500
#define OUTPUT_PASSTHROUGH_ABS_MAX_US 2500
#if HELM_FEATURE_PARAMS_PERSIST
_Static_assert(OUTPUT_PASSTHROUGH_ABS_MIN_US == PARAM_OUTPUT_PULSE_MIN_US &&
                   OUTPUT_PASSTHROUGH_ABS_MAX_US == PARAM_OUTPUT_PULSE_MAX_US,
               "passthrough guard must match params.h's trim limits");
#endif

/* Raw RX ticks -> microseconds with the standard SBUS/CRSF conversion
   EdgeTX/Betaflight use (rx.h's own 172/992/1811 == 988/1500/2012us):
   us = 1500 + (raw - 992) * 5/8. Linear across the WHOLE raw range, not
   just 172-1811, so a transmitter's extended (>100%) endpoints come
   through untouched. */
static uint16_t passthrough_us(uint16_t raw) {
    int32_t us = OUTPUT_SERVO_CENTER_US + (((int32_t)raw - (int32_t)RX_CHANNEL_RAW_CENTER) * 5) / 8;
    if (us < OUTPUT_PASSTHROUGH_ABS_MIN_US) {
        us = OUTPUT_PASSTHROUGH_ABS_MIN_US;
    } else if (us > OUTPUT_PASSTHROUGH_ABS_MAX_US) {
        us = OUTPUT_PASSTHROUGH_ABS_MAX_US;
    }
    return (uint16_t)us;
}

/* Issue #47 backstop: min/max are the slot's physical travel limits, and
   trim is runtime-settable (CLI/S.Port, #39/#42) -- a center set outside
   [min, max] must not be able to command over-travel, neither through
   scaling nor through OUTPUT_FAILSAFE_HOLD's boot-time center seed.
   Order-agnostic in case min > max was set. */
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

/* Resolves one slot's final output value: substitutes per its own
   failsafe policy if its source has nothing valid right now, else scales
   the raw source value through this slot's own endpoint/subtrim
   trim, with reverse folded into that same scaling -- except for a FIXED
   failsafe value, which is already a literal physical position (issue
   #37) and skips scaling/reverse entirely. Also updates lastGoodValue[
   slot] with the final value actually produced, whenever the source IS
   valid, so a later failsafe drop holds the real last physical position,
   not a stale substituted one. */
static uint16_t resolve_slot(uint8_t slot, bool sourceValid, uint16_t rawValue) {
    const OutputSlotConfig *cfg = &slotConfigs[slot];
    const OutputSlotTrim *trim = &slotTrim[slot];

    /* Off (#72): a 0us pulse, i.e. the line stays low -- a servo goes
       limp and an ESC sees signal loss, the honest "nothing wired here".
       Failsafe doesn't apply: there's nothing to fail over from. */
    if (slotSrc[slot] == OUTPUT_SRC_OFF) {
        return 0U;
    }

    if (!sourceValid) {
        if (cfg->failsafePolicy == OUTPUT_FAILSAFE_FIXED) {
            return cfg->failsafeFixedValue;
        }
        return lastGoodValue[slot];
    }

    /* Passthrough means whatever comes in goes out (owner's rule,
       2026-10-14): no min/center/max, no reverse -- endpoints, subtrim,
       reverse and expo for throttle/rudder/pipe channels all live in the
       transmitter, where the pilot wants symmetric authority. Only the
       failsafe policy above and the absolute electrical guard apply. */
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

    /* Reverse swaps which output endpoint each source end lands on --
       sourceMin->max, sourceCenter->center, sourceMax->min -- so center
       (subtrim) stays exactly where it's configured. The old post-scale
       mirror (min + max - value) flipped around the range MIDPOINT
       instead, silently inverting any asymmetric subtrim: a 1000/1550/
       2000 reversed slot sat at 1450 with the stick centered while its
       fixed failsafe was 1550 -- a 100us jump on link loss (bench
       2026-10-13). */
    /* Issue #47: scale_slot() is a straight-line extrapolation, so a raw
       value outside [srcMin, srcMax] (afroflight32's SBUS stub reports a
       flat 0; a glitching receiver could too) drove a slot past its own
       endpoint -- bench-seen at 2115 on a 2000-max slot. Clamping the
       input keeps the piecewise result inside the configured points by
       construction. */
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
                                                   pdMS_TO_TICKS(OUTPUT_TASK_PERIOD_MS * 3));

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(OUTPUT_TASK_PERIOD_MS));

        /* Re-read trim from the param store every tick, not just
           once at output_start() -- otherwise a `param set` (CLI, #39,
           or a future S.Port push, #42) would silently do nothing until
           the next reboot, defeating the entire point of making this
           runtime-settable. Cost is trivial: param_get_u32() only ever
           reads params.c's own RAM cache, never touches flash (that only
           happens on a write) -- a handful of array reads every 20ms,
           same "latest value, poll don't push" philosophy every other
           stage in this chain already uses. */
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
                sourceValid = (mapping.status == RX_STATUS_OK);
                rawValue = mapping.channels[slotSrc[i] - OUTPUT_SRC_CHANNEL_FIRST];
            } else {
                sourceValid = false; /* off -- resolve_slot() returns 0 first */
                rawValue = 0U;
            }

            out.servos[i] = resolve_slot(i, sourceValid, rawValue);
        }

        xQueueOverwrite(output_queue, &out);
        supervisor_kick(handle);
    }
}

void output_start(void) {
    /* Must happen before anything below reads slotTrim[] --
       resolve_slot()'s seeding call a few lines down included (issue
       #39). */
    load_slot_trim();
    load_slot_src();

    output_queue = xQueueCreate(1, sizeof(OutputFrame));

    /* Seed the queue before anything downstream can peek it -- a
       length-1 overwrite queue only holds a valid value once something
       has actually written to it once. Every slot starts with no known-
       good value yet, so this seed goes through the exact same
       substitution path resolve_slot() uses at runtime (sourceValid =
       false), not a separately hand-rolled one. */
    OutputFrame initial = {0};
    initial.status = RX_STATUS_FAILSAFE;
    for (uint8_t i = 0; i < HELM_SERVO_COUNT; i++) {
        lastGoodValue[i] = src_is_channel(slotSrc[i])
                               ? passthrough_us(RX_CHANNEL_RAW_CENTER)
                               : clamp_to_travel(&slotTrim[i], slotTrim[i].center);
        initial.servos[i] = resolve_slot(i, false, 0);
    }
    xQueueOverwrite(output_queue, &initial);

    xTaskCreate(output_task, "output", configMINIMAL_STACK_SIZE, NULL,
                OUTPUT_TASK_PRIORITY, NULL);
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
