/* PC tests for lib/output/output.c (#107): passthrough, scaling through the
   trim, reverse, travel limits, failsafe and routing. output.c is included
   whole, with the real settings store over a RAM flash; the task runs one
   pass at a time on fake mapping and control frames. */
#include "output.c"

#include <stdio.h>
#include <string.h>

#include "fake_rtos.h"

static int failures;

static void check_eq(char const *what, long got, long want) {
    bool const ok = got == want;
    printf("%s %s: %ld (want %ld)\n", ok ? "  ok  " : " FAIL ", what, got, want);
    failures += ok ? 0 : 1;
}

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

/* What mapping and control hand to output's task. */
static MappingFrame fakeMapping;
static ControlFrame fakeControl;

void mapping_get_latest(MappingFrame *out) {
    *out = fakeMapping;
}

void control_get_latest(ControlFrame *out) {
    *out = fakeControl;
}

/* Default routing (params.c): slot 0 CH1, slot 1 Pitch, slot 2 CH3... */
#define SLOT_CH1 0U
#define SLOT_PITCH 1U
#define SLOT_CH3 2U

static void set(ParamId id, uint32_t value) {
    ParamResult const r = param_set_checked(id, value);
    if (r != PARAM_OK) {
        printf(" FAIL setting %s = %lu: %s\n", g_paramDefs[id].name, (unsigned long)value, param_result_code(r));
        failures++;
    }
}

static ParamId trim_id(uint8_t slot, ParamOutputField field) {
    return param_output_slot_id(slot, field);
}

/* Back to defaults: an erased flash, then a fresh read of trim and routing. */
static void reset(void) {
    for (uint16_t i = 0; i < PARAM_COUNT; i++) {
        param_set_u32((ParamId)i, g_paramDefs[i].defaultValue);
    }
    load_slot_trim();
    load_slot_src();
    memset(lastGoodValue, 0, sizeof(lastGoodValue));
}

static void test_passthrough(void) {
    reset();
    check_eq("CH1 center 992 -> 1500 us", resolve_slot(SLOT_CH1, true, 992), 1500);
    check_eq("CH1 172 -> 988 us", resolve_slot(SLOT_CH1, true, 172), 988);
    check_eq("CH1 1811 -> 2011 us", resolve_slot(SLOT_CH1, true, 1811), 2011);
    check_eq("CH1 extended 2047 -> 2159 us", resolve_slot(SLOT_CH1, true, 2047), 2159);
    check_eq("electrical limit: 5000 -> 2500 us", passthrough_us(5000), 2500);
    check("default trim: 1000/1500/2000, not reversed (#106)",
          slotTrim[SLOT_CH1].min == 1000 && slotTrim[SLOT_CH1].center == 1500 && slotTrim[SLOT_CH1].max == 2000 &&
              !slotTrim[SLOT_CH1].reversed);
    set(trim_id(SLOT_CH1, PARAM_OUTPUT_FIELD_REVERSED), 1);
    set(trim_id(SLOT_CH1, PARAM_OUTPUT_FIELD_CENTER), 1550);
    load_slot_trim();
    check("passthrough ignores reverse and center", resolve_slot(SLOT_CH1, true, 992) == 1500 &&
                                                          resolve_slot(SLOT_CH1, true, 172) == 988);
    set(trim_id(SLOT_CH3, PARAM_OUTPUT_FIELD_MAX), 1800);
    load_slot_trim();
    check_eq("passthrough ignores its own max", resolve_slot(SLOT_CH3, true, 1811), 2011);
}

static void test_function(void) {
    reset();
    check_eq("Pitch 172 -> min 1000", resolve_slot(SLOT_PITCH, true, 172), 1000);
    check_eq("Pitch 992 -> center 1500", resolve_slot(SLOT_PITCH, true, 992), 1500);
    check_eq("Pitch 1811 -> max 2000", resolve_slot(SLOT_PITCH, true, 1811), 2000);
    check_eq("Pitch 582 (half way down) -> 1250", resolve_slot(SLOT_PITCH, true, 582), 1250);
    check_eq("below the range clamps to min", resolve_slot(SLOT_PITCH, true, 100), 1000);
    check_eq("above the range clamps to max (#47)", resolve_slot(SLOT_PITCH, true, 2047), 2000);

    /* Asymmetric center: each half scales on its own (trim tabs, #39). */
    set(trim_id(SLOT_PITCH, PARAM_OUTPUT_FIELD_CENTER), 1600);
    load_slot_trim();
    check_eq("center 1600: 992 -> 1600", resolve_slot(SLOT_PITCH, true, 992), 1600);
    check_eq("center 1600: 172 -> 1000", resolve_slot(SLOT_PITCH, true, 172), 1000);
    check_eq("center 1600: 1811 -> 2000", resolve_slot(SLOT_PITCH, true, 1811), 2000);
    check_eq("center 1600: 582 -> 1300 (lower half)", resolve_slot(SLOT_PITCH, true, 582), 1300);

    /* Reverse swaps the ends and keeps the center where it is. */
    set(trim_id(SLOT_PITCH, PARAM_OUTPUT_FIELD_REVERSED), 1);
    load_slot_trim();
    check_eq("reversed: 172 -> 2000", resolve_slot(SLOT_PITCH, true, 172), 2000);
    check_eq("reversed: 1811 -> 1000", resolve_slot(SLOT_PITCH, true, 1811), 1000);
    check_eq("reversed: 992 -> 1600, center kept", resolve_slot(SLOT_PITCH, true, 992), 1600);

    /* Pinned to one position: zero-length halves don't divide by zero. */
    reset();
    set(trim_id(SLOT_PITCH, PARAM_OUTPUT_FIELD_MIN), 1500);
    set(trim_id(SLOT_PITCH, PARAM_OUTPUT_FIELD_MAX), 1500);
    load_slot_trim();
    check_eq("min = center = max: always 1500", resolve_slot(SLOT_PITCH, true, 1811), 1500);
    check_eq("scale_slot with zero-length lower half", scale_slot(500, 500, 500, 900, 1100, 1200, 1300), 1100);
    check_eq("scale_slot with zero-length upper half", scale_slot(900, 100, 900, 900, 1100, 1200, 1300), 1200);
}

static void test_failsafe(void) {
    reset();
    check_eq("HOLD before any valid value: no pulses (#80)", resolve_slot(SLOT_CH1, false, 0), 0);
    resolve_slot(SLOT_CH1, true, 1300);
    check_eq("HOLD repeats the last pulse", resolve_slot(SLOT_CH1, false, 0), passthrough_us(1300));

    set(trim_id(SLOT_PITCH, PARAM_OUTPUT_FIELD_REVERSED), 1);
    load_slot_trim();
    uint16_t const pitchPulse = resolve_slot(SLOT_PITCH, true, 400);
    check_eq("HOLD on a function repeats the scaled, reversed pulse", resolve_slot(SLOT_PITCH, false, 0),
             pitchPulse);

    set(param_output_fs_id(SLOT_CH1), PARAM_FS_NO_PULSE);
    load_slot_trim();
    check_eq("NO_PULSE: 0", resolve_slot(SLOT_CH1, false, 0), 0);

    set(param_output_fs_id(SLOT_CH3), PARAM_FS_VALUE);
    set(param_output_fs_value_id(SLOT_CH3), 1100);
    load_slot_trim();
    check_eq("VALUE on passthrough: the literal 1100", resolve_slot(SLOT_CH3, false, 0), 1100);

    set(param_output_fs_id(SLOT_PITCH), PARAM_FS_VALUE);
    set(param_output_fs_value_id(SLOT_PITCH), 900);
    set(trim_id(SLOT_PITCH, PARAM_OUTPUT_FIELD_MIN), 1200);
    load_slot_trim();
    check_eq("VALUE on a function: kept inside travel (900 -> min 1200)", resolve_slot(SLOT_PITCH, false, 0), 1200);
}

static void test_routing(void) {
    reset();
    set(param_output_src_id(SLOT_CH3), PARAM_SRC_OFF);
    load_slot_src();
    check_eq("src off: no pulses even with a valid value", resolve_slot(SLOT_CH3, true, 992), 0);

    /* Only a corrupt record can hold this; the checked setter refuses it. */
    check("an unknown source can't be set", param_set_checked(param_output_src_id(SLOT_CH3), 20U) != PARAM_OK);
    param_set_u32(param_output_src_id(SLOT_CH3), 20U);
    load_slot_src();
    check_eq("unknown source in the record: the output is off", slotSrc[SLOT_CH3], OUTPUT_SRC_OFF);

    set(param_output_src_id(SLOT_CH3), 12U);
    load_slot_src();
    OutputSlotInfo info;
    check("slot info: CH12 passthrough", output_slot_info(SLOT_CH3, &info) && info.isPassthrough &&
                                             info.channelIndex == 11U && strcmp(info.label, "S3") == 0);
    check("slot info: Pitch", output_slot_info(SLOT_PITCH, &info) && !info.isPassthrough &&
                                  strcmp(info.function, "pitch") == 0);
    check("slot info: past the last slot", !output_slot_info(HELM_SERVO_COUNT, &info));
}

static void test_task(void) {
    reset();
    output_start();
    OutputFrame out;
    output_get_latest(&out);
    bool none = true;
    for (int i = 0; i < HELM_SERVO_COUNT; i++) {
        none = none && out.servos[i] == 0U;
    }
    check("after start, before any input: no pulses anywhere (#80)", none);

    for (int i = 0; i < RX_MAX_CHANNELS; i++) {
        fakeMapping.channels[i] = 992;
    }
    fakeMapping.channels[0] = 1811;
    fakeMapping.status = RX_STATUS_OK;
    fakeControl.pitchActive = true;
    fakeControl.pitchOutput = 172;
    fake_run_task(fake_last_task, 1);
    output_get_latest(&out);
    check_eq("one pass: CH1 1811 -> S1 2011", out.servos[0], 2011);
    check_eq("one pass: Pitch 172 -> S2 1000", out.servos[1], 1000);
    check_eq("one pass: CH3 992 -> S3 1500", out.servos[2], 1500);
    check_eq("status passes through", out.status, RX_STATUS_OK);

    /* A trim change applies on the next pass, no restart (#39). */
    set(trim_id(SLOT_PITCH, PARAM_OUTPUT_FIELD_MIN), 1100);
    fake_run_task(fake_last_task, 1);
    output_get_latest(&out);
    check_eq("trim applies on the next pass", out.servos[1], 1100);

    /* Raw 0 on an OK link is the receiver's "no pulses" (#66). */
    fakeMapping.channels[0] = 0;
    fake_run_task(fake_last_task, 1);
    output_get_latest(&out);
    check_eq("raw 0 is not live: S1 holds 2011", out.servos[0], 2011);

    fakeMapping.channels[0] = 500;
    fakeMapping.status = RX_STATUS_FAILSAFE;
    fakeControl.pitchActive = false;
    fake_run_task(fake_last_task, 1);
    output_get_latest(&out);
    check_eq("receiver failsafe: S1 holds 2011", out.servos[0], 2011);
    check_eq("Pitch inactive: S2 holds 1100", out.servos[1], 1100);
    check_eq("status FAILSAFE", out.status, RX_STATUS_FAILSAFE);
}

int main(void) {
    params_init();
    test_passthrough();
    test_function();
    test_failsafe();
    test_routing();
    test_task();
    printf("%s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
