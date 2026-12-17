/* PC tests for lib/sensors/mag_cal.c (#177): compass calibration (hard
   and soft iron) from a module turned through every direction, and the
   heading from the module alone. */
#include "mag_cal.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>

static int failures;

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

#define RAD (3.14159265f / 180.0f)

/* The Earth's field in southern Sweden: about 50 uT, 71 deg down.
   North, east, down. */
static float const kEarth[3] = {16.6f, 0.0f, 48.2f};

/* A vector in north-east-down seen from a boat at heading, pitch (bow
   up) and roll (right side down), aerospace order: yaw, then pitch, then
   roll. */
static void to_boat(float const ned[3], float headingDeg, float pitchDeg, float rollDeg, float out[3]) {
    float const cy = cosf(headingDeg * RAD), sy = sinf(headingDeg * RAD);
    float const cp = cosf(pitchDeg * RAD), sp = sinf(pitchDeg * RAD);
    float const cr = cosf(rollDeg * RAD), sr = sinf(rollDeg * RAD);
    /* Boat-from-earth: the transpose of earth-from-boat Rz(y) Ry(p) Rx(r). */
    float const m[3][3] = {
        {cp * cy, cp * sy, -sp},
        {sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, sr * cp},
        {cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp},
    };
    for (int r = 0; r < 3; r++) {
        out[r] = m[r][0] * ned[0] + m[r][1] * ned[1] + m[r][2] * ned[2];
    }
}

static float heading_at(float headingDeg, float pitchDeg, float rollDeg, bool *ok) {
    float field[3];
    to_boat(kEarth, headingDeg, pitchDeg, rollDeg, field);
    float h = -1.0f;
    *ok = mag_heading_deg(field, &h);
    return h;
}

static float angle_error(float a, float b) {
    float d = fmodf(a - b + 540.0f, 360.0f) - 180.0f;
    return fabsf(d);
}

static void heading_tests(void) {
    bool ok = false;
    bool all = true;
    float worst = 0.0f;
    for (int h = 0; h < 360; h += 15) {
        float const got = heading_at((float)h, 0.0f, 0.0f, &ok);
        all = all && ok;
        float const e = angle_error(got, (float)h);
        worst = e > worst ? e : worst;
    }
    check("level, every heading: valid and within 0.01 deg", all && worst < 0.01f);

    float const east = heading_at(90.0f, 0.0f, 0.0f, &ok);
    check("level, bow east: 90", ok && angle_error(east, 90.0f) < 0.01f);
    float const west = heading_at(270.0f, 0.0f, 0.0f, &ok);
    check("level, bow west: 270", ok && angle_error(west, 270.0f) < 0.01f);

    /* The module alone (#177): no attitude, so heel swings it, as any
       magnetic compass. At 71 deg down, 10 deg of heel bow north puts
       8 uT of the vertical field on the right axis: about 26 deg. */
    float const heeled = heading_at(0.0f, 0.0f, 10.0f, &ok);
    printf("        (heeled 10 deg, bow north: %.1f deg off)\n", (double)angle_error(heeled, 0.0f));
    check("heeled 10, bow north: off by 20-30 deg (level only, by design)",
          ok && angle_error(heeled, 0.0f) > 20.0f && angle_error(heeled, 0.0f) < 30.0f);

    float const vertical[3] = {0.0f, 0.0f, 50.0f};
    float h = 0.0f;
    check("field straight down: no heading", !mag_heading_deg(vertical, &h));
}

/* Soft iron along no particular axis (symmetric) and hard iron. */
static float const kOffset[3] = {-12.0f, 31.0f, 40.0f}; /* about the bench's 103 uT total */
static float const kSoft[3][3] = {{1.05f, 0.06f, -0.04f}, {0.06f, 0.95f, 0.03f}, {-0.04f, 0.03f, 1.0f}};

static uint32_t noiseState = 1U;
static float noise(float amplitude) {
    noiseState = noiseState * 1664525U + 1013904223U;
    return amplitude * ((float)(noiseState >> 8) / 8388608.0f - 1.0f);
}

/* One direction (unit), as the chip sees it, radius scaled by bend
   (1: an Earth field; else a field that changes as the module moves). */
static void raw_of(float const dir[3], float radius, float noiseUt, float out[3]) {
    for (int r = 0; r < 3; r++) {
        out[r] = kOffset[r] + radius * (kSoft[r][0] * dir[0] + kSoft[r][1] * dir[1] + kSoft[r][2] * dir[2]) +
                 noise(noiseUt);
    }
}

/* Turned through every direction, twice (the first pass mostly goes
   into the first fit, before the sectors count). topDeg: the highest
   elevation reached. bend: radius changes by this much with direction. */
static void sweep(MagCal *cal, float radius, float noiseUt, int topDeg, float bend, bool flat) {
    for (int pass = 0; pass < 2; pass++) {
        for (int a = 0; a < 360; a += 10) {
            for (int e = -80; e <= topDeg; e += 10) {
                float const el = flat ? 0.0f : (float)e * RAD;
                float const az = (float)a * RAD;
                float const dir[3] = {cosf(el) * cosf(az), cosf(el) * sinf(az), sinf(el)};
                float const rr = radius * (1.0f + bend * sinf(3.0f * az) * cosf(2.0f * el));
                float raw[3];
                raw_of(dir, rr, noiseUt, raw);
                mag_cal_add(cal, raw);
            }
        }
    }
}

/* Every corrected sample of a clean sweep on the same sphere: worst
   radius against the mean, as a share. */
static float corrected_spread(float const off[3], float const soft[3][3], float *meanOut) {
    float lo = 1e9f;
    float hi = 0.0f;
    float sum = 0.0f;
    int n = 0;
    for (int a = 0; a < 360; a += 15) {
        for (int e = -90; e <= 90; e += 15) {
            float const dir[3] = {cosf((float)e * RAD) * cosf((float)a * RAD), cosf((float)e * RAD) * sinf((float)a * RAD),
                                  sinf((float)e * RAD)};
            float raw[3];
            raw_of(dir, 50.0f, 0.0f, raw);
            float d[3];
            for (int i = 0; i < 3; i++) {
                d[i] = raw[i] - off[i];
            }
            float c2 = 0.0f;
            for (int r = 0; r < 3; r++) {
                float const c = soft[r][0] * d[0] + soft[r][1] * d[1] + soft[r][2] * d[2];
                c2 += c * c;
            }
            float const len = sqrtf(c2);
            lo = len < lo ? len : lo;
            hi = len > hi ? len : hi;
            sum += len;
            n++;
        }
    }
    *meanOut = sum / (float)n;
    return (hi - lo) / *meanOut;
}

static float offset_error(float const off[3]) {
    float worst = 0.0f;
    for (int i = 0; i < 3; i++) {
        float const e = fabsf(off[i] - kOffset[i]);
        worst = e > worst ? e : worst;
    }
    return worst;
}

static void calibration_tests(void) {
    static MagCal cal;
    float off[3] = {0};
    float soft[3][3] = {{0}};
    MagCalStatus st;

    mag_cal_start(&cal);
    mag_cal_status(&cal, &st);
    check("nothing yet: no fit, coverage 0", !st.fitted && st.coverage_pct == 0U && st.cells == 0U);
    sweep(&cal, 50.0f, 0.0f, 80, 0.0f, false);
    mag_cal_status(&cal, &st);
    printf("        (coverage %u %%, cells 0x%06lX, radius %.2f uT, residual %.4f %%)\n", (unsigned)st.coverage_pct,
           (unsigned long)st.cells, (double)st.radius_ut, (double)st.residual_pct);
    check("turned every way: all 24 sectors", st.coverage_pct == 100U && st.cells == 0xFFFFFFUL);
    check("...residual about 0", st.fitted && st.residual_pct < 0.05f);
    MagCalResult r = mag_cal_finish(&cal, off, soft);
    check("...OK", r == MAG_CAL_OK);
    check("...offset within 0.01 uT", offset_error(off) < 0.01f);
    float mean = 0.0f;
    float const spread = corrected_spread(off, soft, &mean);
    printf("        (corrected: radius %.2f uT, spread %.5f %%)\n", (double)mean, (double)(spread * 100.0f));
    check("...soft iron, off-axis too: every direction the same radius (0.01 %)", spread < 0.0001f);
    check("...soft matrix symmetric", fabsf(soft[0][1] - soft[1][0]) < 1e-5f && fabsf(soft[0][2] - soft[2][0]) < 1e-5f &&
                                          fabsf(soft[1][2] - soft[2][1]) < 1e-5f);
    check("...off-diagonal found (not axis-aligned)", fabsf(soft[0][1]) > 0.01f);

    /* The IST8310's noise, about 0.3 uT. */
    mag_cal_start(&cal);
    sweep(&cal, 50.0f, 0.3f, 80, 0.0f, false);
    mag_cal_status(&cal, &st);
    r = mag_cal_finish(&cal, off, soft);
    printf("        (noise 0.3 uT: offset off by %.3f uT, residual %.2f %%)\n", (double)offset_error(off),
           (double)st.residual_pct);
    check("noise 0.3 uT: OK, offset within 0.1 uT, residual under 1 %",
          r == MAG_CAL_OK && offset_error(off) < 0.1f && st.residual_pct < 1.0f);

    /* The bench, 2026-12-16: a few moments near the desk, where the field
       is 100 uT, moved a min/max offset by 13 uT. The fit's gate leaves
       them out. */
    mag_cal_start(&cal);
    sweep(&cal, 50.0f, 0.0f, 80, 0.0f, false);
    for (int i = 0; i < 10; i++) {
        float const nearDesk[3] = {kOffset[0] + 75.0f + 2.0f * (float)i, kOffset[1] + 10.0f, kOffset[2] + 60.0f};
        mag_cal_add(&cal, nearDesk);
    }
    r = mag_cal_finish(&cal, off, soft);
    check("10 samples near the desk: OK, offset within 0.01 uT", r == MAG_CAL_OK && offset_error(off) < 0.01f);
    check("...the gate left all 10 out", cal.rejected == 10U);

    /* Never quite upside down: the top cap missing. The fit doesn't need
       the extremes. */
    mag_cal_start(&cal);
    sweep(&cal, 50.0f, 0.0f, 40, 0.0f, false);
    mag_cal_status(&cal, &st);
    r = mag_cal_finish(&cal, off, soft);
    printf("        (top 50 deg missing: coverage %u %%)\n", (unsigned)st.coverage_pct);
    check("top 50 deg never reached: OK, offset still exact", r == MAG_CAL_OK && offset_error(off) < 0.01f);
    check("...and its sectors are missing from coverage", st.coverage_pct < 100U);

    /* Three slow flat turns, around Z only. */
    mag_cal_start(&cal);
    for (int a = 0; a < 3 * 360; a += 2) {
        float const az = (float)a * RAD;
        float const dir[3] = {cosf(az), sinf(az), 0.0f};
        float raw[3];
        raw_of(dir, 50.0f, 0.3f, raw);
        mag_cal_add(&cal, raw);
    }
    printf("        (flat turns: %u counted)\n", (unsigned)cal.samples);
    check("turned flat, around Z only: NOT_TURNED", mag_cal_finish(&cal, off, soft) == MAG_CAL_NOT_TURNED);

    /* A field that bends as the module moves (steel nearby): no
       ellipsoid fits it well. */
    mag_cal_start(&cal);
    sweep(&cal, 50.0f, 0.0f, 80, 0.15f, false);
    mag_cal_status(&cal, &st);
    printf("        (bent field: residual %.1f %%)\n", (double)st.residual_pct);
    check("a field that bends 15 %: POOR_FIT", mag_cal_finish(&cal, off, soft) == MAG_CAL_POOR_FIT);

    /* The bench: lying still, its noise alone fitted as a 1 uT sphere
       and "covered" 54 %. */
    mag_cal_start(&cal);
    for (int i = 0; i < 600; i++) {
        float const still[3] = {kOffset[0] + noise(0.5f), kOffset[1] + noise(0.5f), kOffset[2] + noise(0.5f)};
        mag_cal_add(&cal, still);
    }
    mag_cal_status(&cal, &st);
    printf("        (lying still: %u of 600 counted)\n", (unsigned)cal.samples);
    check("lying still with noise: coverage 0, nothing rejected", st.coverage_pct == 0U && cal.rejected == 0U);
    check("...hardly any counted, so not OK", cal.samples < 50U && mag_cal_finish(&cal, off, soft) != MAG_CAL_OK);

    /* The floor, 2026-12-17: turned well, then put down next to a tool
       for 30 s (1500 samples of one spot, 10 uT off). Not moving, they
       don't count. */
    mag_cal_start(&cal);
    sweep(&cal, 50.0f, 0.3f, 80, 0.0f, false);
    uint32_t const turned = cal.samples;
    for (int i = 0; i < 1500; i++) {
        float const dir[3] = {0.6f, 0.0f, 0.8f};
        float raw[3];
        raw_of(dir, 50.0f, 0.3f, raw);
        raw[0] += 10.0f;
        mag_cal_add(&cal, raw);
    }
    r = mag_cal_finish(&cal, off, soft);
    printf("        (put down next to a tool: %u of 1500 counted, offset off by %.3f uT)\n",
           (unsigned)(cal.samples - turned), (double)offset_error(off));
    check("put down next to a tool for 30 s: OK, offset within 0.1 uT", r == MAG_CAL_OK && offset_error(off) < 0.1f);

    mag_cal_start(&cal);
    for (int i = 0; i < 100; i++) {
        mag_cal_add(&cal, kOffset);
    }
    check("100 samples: TOO_FEW", mag_cal_finish(&cal, off, soft) == MAG_CAL_TOO_FEW);

    mag_cal_start(&cal);
    sweep(&cal, 300.0f, 0.0f, 80, 0.0f, false);
    check("a magnet's 300 uT: FIELD_RANGE", mag_cal_finish(&cal, off, soft) == MAG_CAL_FIELD_RANGE);

    mag_cal_start(&cal);
    float const bad[3] = {NAN, 0.0f, 0.0f};
    mag_cal_add(&cal, bad);
    check("NaN: not counted", cal.samples == 0U);
}

/* A flat turn of the boat (#180): the corrected field in boat axes at
   heading h, a centre left over from the calibration, and z the
   vertical part (zWobble: how much it changes around the turn). */
static void flat_turn(MagLevel *level, float const centre[2], int fromDeg, int toDeg, float zWobble, float noiseUt) {
    for (int h = fromDeg; h < toDeg; h += 2) {
        float const hr = (float)h * RAD;
        float const boat[3] = {centre[0] + 17.0f * cosf(hr) + noise(noiseUt),
                               centre[1] - 17.0f * sinf(hr) + noise(noiseUt), 45.0f + zWobble * sinf(hr)};
        mag_level_add(level, boat);
    }
}

static void level_tests(void) {
    static MagLevel level;
    MagLevelStatus st;
    float centre[2] = {0.0f, 0.0f};
    float const left[2] = {3.0f, -2.0f}; /* the nailed floor left about 3 uT */

    mag_level_start(&level);
    flat_turn(&level, left, 0, 360, 0.0f, 0.2f);
    mag_level_status(&level, &st);
    printf("        (flat turn: %u samples, centre %.2f %.2f, radius %.2f, residual %.2f %%, vertical %.2f)\n",
           (unsigned)level.samples, (double)st.centre_ut[0], (double)st.centre_ut[1], (double)st.radius_ut,
           (double)st.residual_pct, (double)st.vertical_spread_ut);
    MagCalResult r = mag_level_finish(&level, centre);
    check("flat turn, 3 uT left over: OK, centre found within 0.1 uT",
          r == MAG_CAL_OK && fabsf(centre[0] - left[0]) < 0.1f && fabsf(centre[1] - left[1]) < 0.1f);
    /* Before and after, over every heading. */
    float worstBefore = 0.0f;
    float worstAfter = 0.0f;
    for (int h = 0; h < 360; h += 15) {
        float const hr = (float)h * RAD;
        float const boat[3] = {left[0] + 17.0f * cosf(hr), left[1] - 17.0f * sinf(hr), 45.0f};
        float const fixed[3] = {boat[0] - centre[0], boat[1] - centre[1], boat[2]};
        float before = 0.0f;
        float after = 0.0f;
        (void)mag_heading_deg(boat, &before);
        (void)mag_heading_deg(fixed, &after);
        worstBefore = fmaxf(worstBefore, angle_error(before, (float)h));
        worstAfter = fmaxf(worstAfter, angle_error(after, (float)h));
    }
    printf("        (heading error: %.1f deg before, %.2f after)\n", (double)worstBefore, (double)worstAfter);
    check("...heading within 0.5 deg after, every heading", worstAfter < 0.5f && worstBefore > 10.0f);

    mag_level_start(&level);
    for (int pass = 0; pass < 3; pass++) {
        flat_turn(&level, left, 0, 200, 0.0f, 0.2f); /* back and forth over the same half */
    }
    check("half a turn, back and forth: NOT_TURNED", mag_level_finish(&level, centre) == MAG_CAL_NOT_TURNED);

    mag_level_start(&level);
    flat_turn(&level, left, 0, 360, 4.0f, 0.2f);
    mag_level_status(&level, &st);
    printf("        (tilted or near steel: vertical spread %.2f uT)\n", (double)st.vertical_spread_ut);
    check("vertical part swings 4 uT (tilted, or steel at that spot): POOR_FIT",
          mag_level_finish(&level, centre) == MAG_CAL_POOR_FIT);

    float const farOff[2] = {12.0f, 0.0f};
    mag_level_start(&level);
    flat_turn(&level, farOff, 0, 360, 0.0f, 0.2f);
    check("12 uT off: POOR_FIT (not a small correction)", mag_level_finish(&level, centre) == MAG_CAL_POOR_FIT);

    mag_level_start(&level);
    for (int i = 0; i < 30; i++) {
        float const boat[3] = {17.0f * cosf((float)i * 12.0f * RAD), -17.0f * sinf((float)i * 12.0f * RAD), 45.0f};
        mag_level_add(&level, boat);
    }
    check("30 samples: TOO_FEW", mag_level_finish(&level, centre) == MAG_CAL_TOO_FEW);

    mag_level_start(&level);
    for (int i = 0; i < 500; i++) {
        float const still[3] = {17.0f + noise(0.3f), noise(0.3f), 45.0f};
        mag_level_add(&level, still);
    }
    check("lying still: hardly any counted", level.samples < 10U);

    float const m[3][3] = {{0.945f, -0.008f, 0.018f}, {-0.008f, 1.04f, 0.06f}, {0.018f, 0.06f, 1.028f}};
    float const want[3] = {1.0f, -2.0f, 3.0f};
    float b[3];
    for (int i = 0; i < 3; i++) {
        b[i] = m[i][0] * want[0] + m[i][1] * want[1] + m[i][2] * want[2];
    }
    float x[3] = {0};
    check("solve3", mag_cal_solve3(m, b, x) && fabsf(x[0] - 1.0f) < 1e-4f && fabsf(x[1] + 2.0f) < 1e-4f &&
                        fabsf(x[2] - 3.0f) < 1e-4f);
}

int main(void) {
    heading_tests();
    calibration_tests();
    level_tests();
    if (failures > 0) {
        printf("%d failed\n", failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
