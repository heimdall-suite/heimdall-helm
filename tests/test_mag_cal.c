/* PC tests for lib/sensors/mag_cal.c (#177): compass calibration from a
   module turned through every direction, and the tilt-compensated
   heading. */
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
    float const upNed[3] = {0.0f, 0.0f, -1.0f};
    float field[3];
    float up[3];
    to_boat(kEarth, headingDeg, pitchDeg, rollDeg, field);
    to_boat(upNed, headingDeg, pitchDeg, rollDeg, up);
    float h = -1.0f;
    *ok = mag_heading_deg(field, up, &h);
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
        for (int p = -20; p <= 20; p += 10) {
            for (int r = -30; r <= 30; r += 15) {
                float const got = heading_at((float)h, (float)p, (float)r, &ok);
                all = all && ok;
                float const e = angle_error(got, (float)h);
                worst = e > worst ? e : worst;
            }
        }
    }
    check("every heading, pitched +-20 and heeled +-30: valid", all);
    check("...and within 0.01 deg", worst < 0.01f);

    float const east = heading_at(90.0f, 0.0f, 0.0f, &ok);
    check("level, bow east: 90", ok && angle_error(east, 90.0f) < 0.01f);
    float const west = heading_at(270.0f, 5.0f, -10.0f, &ok);
    check("bow west, pitched and heeled: 270", ok && angle_error(west, 270.0f) < 0.01f);

    /* Without tilt compensation the 48 uT down would swing a heeled
       heading by tens of degrees: make sure it is used. */
    float field[3];
    to_boat(kEarth, 0.0f, 0.0f, 20.0f, field);
    float const level[3] = {0.0f, 0.0f, -1.0f};
    float h = 0.0f;
    (void)mag_heading_deg(field, level, &h);
    check("heeled 20, but told level: off by over 10 deg (the up vector matters)", angle_error(h, 0.0f) > 10.0f);

    float const vertical[3] = {0.0f, 0.0f, 50.0f};
    check("field straight down: no heading", !mag_heading_deg(vertical, level, &h));
    float const bowUp[3] = {-1.0f, 0.0f, 0.0f};
    check("bow straight up: no heading", !mag_heading_deg(kEarth, bowUp, &h));
}

/* A module turned through every direction: the field on a sphere,
   stretched per axis (soft iron) and moved (hard iron). */
static void sweep(MagCal *cal, float const offset[3], float const gain[3], float radius, bool aroundZOnly) {
    for (int a = 0; a < 360; a += 10) {
        for (int e = -80; e <= 80; e += 10) {
            float const el = aroundZOnly ? 0.0f : (float)e * RAD;
            float const dir[3] = {cosf(el) * cosf((float)a * RAD), cosf(el) * sinf((float)a * RAD), sinf(el)};
            float raw[3];
            for (int i = 0; i < 3; i++) {
                raw[i] = offset[i] + gain[i] * radius * dir[i];
            }
            mag_cal_add(cal, raw);
        }
    }
    /* The poles themselves, so every axis reaches its full range. */
    if (!aroundZOnly) {
        for (int s = -1; s <= 1; s += 2) {
            float const raw[3] = {offset[0], offset[1], offset[2] + (float)s * gain[2] * radius};
            mag_cal_add(cal, raw);
        }
    }
}

static void calibration_tests(void) {
    float const offset[3] = {-12.0f, 31.0f, 40.0f}; /* about the bench's 103 uT total */
    float const gain[3] = {1.05f, 0.95f, 1.0f};
    MagCal cal;
    float off[3] = {0};
    float scale[3] = {0};

    mag_cal_start(&cal);
    check("nothing yet: coverage 0", mag_cal_coverage_pct(&cal) == 0U);
    sweep(&cal, offset, gain, 50.0f, false);
    MagCalResult r = mag_cal_finish(&cal, off, scale);
    check("turned through every direction: OK", r == MAG_CAL_OK);
    bool offsetsRight = true;
    for (int i = 0; i < 3; i++) {
        offsetsRight = offsetsRight && fabsf(off[i] - offset[i]) < 0.01f;
    }
    check("...offset found", offsetsRight);
    /* Corrected: every axis the same radius. */
    float const r0 = gain[0] * scale[0];
    check("...scales even the axes out", fabsf(gain[1] * scale[1] - r0) < 0.001f && fabsf(gain[2] * scale[2] - r0) < 0.001f);
    printf("        (coverage %u %%)\n", (unsigned)mag_cal_coverage_pct(&cal));
    /* Not 100: equal elevation steps crowd the poles. */
    check("...coverage over 80 %", mag_cal_coverage_pct(&cal) >= 80U);

    /* The bench, 2026-12-16: a few moments near the desk, where the field
       is 100 uT, moved a min/max offset by 13 uT. The fit barely notices. */
    mag_cal_start(&cal);
    sweep(&cal, offset, gain, 50.0f, false);
    for (int i = 0; i < 10; i++) {
        float const nearDesk[3] = {offset[0] + 75.0f, offset[1] + 10.0f, offset[2] + 60.0f};
        mag_cal_add(&cal, nearDesk);
    }
    r = mag_cal_finish(&cal, off, scale);
    float worst = 0.0f;
    for (int i = 0; i < 3; i++) {
        float const e = fabsf(off[i] - offset[i]);
        worst = e > worst ? e : worst;
    }
    printf("        (10 desk samples in %u: offset off by %.2f uT)\n", (unsigned)cal.samples, (double)worst);
    check("10 samples near the desk: offset still within 0.1 uT", r == MAG_CAL_OK && worst < 0.1f);
    check("...the gate left all 10 out", cal.rejected == 10U);

    /* Never quite upside down: the top cap missing. Min/max would put the
       Z offset too low; the fit doesn't need the extremes. */
    mag_cal_start(&cal);
    for (int a = 0; a < 360; a += 10) {
        for (int e = -90; e <= 50; e += 10) {
            float const el = (float)e * RAD;
            float const dir[3] = {cosf(el) * cosf((float)a * RAD), cosf(el) * sinf((float)a * RAD), sinf(el)};
            float raw[3];
            for (int i = 0; i < 3; i++) {
                raw[i] = offset[i] + gain[i] * 50.0f * dir[i];
            }
            mag_cal_add(&cal, raw);
        }
    }
    r = mag_cal_finish(&cal, off, scale);
    check("top 40 deg never reached: offset still exact", r == MAG_CAL_OK && fabsf(off[2] - offset[2]) < 0.01f);

    mag_cal_start(&cal);
    sweep(&cal, offset, gain, 50.0f, true);
    check("turned flat, around Z only: NOT_TURNED", mag_cal_finish(&cal, off, scale) == MAG_CAL_NOT_TURNED);

    mag_cal_start(&cal);
    for (int i = 0; i < 100; i++) {
        mag_cal_add(&cal, offset);
    }
    check("100 samples: TOO_FEW", mag_cal_finish(&cal, off, scale) == MAG_CAL_TOO_FEW);

    mag_cal_start(&cal);
    sweep(&cal, offset, gain, 300.0f, false);
    check("a magnet's 300 uT: FIELD_RANGE", mag_cal_finish(&cal, off, scale) == MAG_CAL_FIELD_RANGE);

    mag_cal_start(&cal);
    float const bad[3] = {NAN, 0.0f, 0.0f};
    mag_cal_add(&cal, bad);
    check("NaN: not counted", cal.samples == 0U);
}

int main(void) {
    heading_tests();
    calibration_tests();
    if (failures > 0) {
        printf("%d failed\n", failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}
