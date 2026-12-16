/* PC tests for lib/sensors/accel_offset.c (#173): the offset from two
   still readings with the board turned 180 degrees between them. */
#include "accel_offset.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>

static int failures;

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

/* A board on a surface tilted (tx, ty) g in its own axes, with offset
   (ox, oy): turned 180 degrees about its Z, the tilt changes sign. */
static void readings(float tx, float ty, float ox, float oy, float first[3], float second[3]) {
    float const z = -sqrtf(1.0f - tx * tx - ty * ty);
    first[0] = ox + tx;
    first[1] = oy + ty;
    first[2] = z;
    second[0] = ox - tx;
    second[1] = oy - ty;
    second[2] = z;
}

int main(void) {
    float a[3];
    float b[3];
    int32_t const none[2] = {0, 0};
    int32_t out[2] = {0, 0};

    /* The Naze32 on the desk, 2026-12-16: +40/-61 then -4/-38 mg. */
    float const nazeFirst[3] = {0.040f, -0.061f, -0.994f};
    float const nazeSecond[3] = {-0.004f, -0.038f, -0.994f};
    AccelOffsetResult r = accel_offset_compute(nazeFirst, nazeSecond, 183.0f, none, out);
    check("bench readings: offset +18 / -50 mg", r == ACCEL_OFFSET_OK && out[0] == 18 && out[1] == -50);

    readings(0.035f, -0.020f, 0.018f, -0.050f, a, b);
    r = accel_offset_compute(a, b, -178.0f, none, out);
    check("a sloping surface cancels; the turn's sign doesn't matter",
          r == ACCEL_OFFSET_OK && out[0] == 18 && out[1] == -50);

    /* A second run measures what's left and adds it to the offset in use. */
    int32_t const inUse[2] = {18, -50};
    readings(0.010f, 0.020f, 0.002f, -0.003f, a, b);
    r = accel_offset_compute(a, b, 180.0f, inUse, out);
    check("a second run adds what's left: 20 / -53", r == ACCEL_OFFSET_OK && out[0] == 20 && out[1] == -53);

    readings(0.0f, 0.0f, 0.0f, 0.0f, a, b);
    r = accel_offset_compute(a, b, 180.0f, none, out);
    check("no offset: 0 / 0", r == ACCEL_OFFSET_OK && out[0] == 0 && out[1] == 0);

    readings(0.010f, 0.0f, 0.020f, 0.0f, a, b);
    check("turned 140 degrees: rejected", accel_offset_compute(a, b, 140.0f, none, out) == ACCEL_OFFSET_NOT_TURNED);
    check("turned 220 degrees: rejected", accel_offset_compute(a, b, 220.0f, none, out) == ACCEL_OFFSET_NOT_TURNED);
    check("turned 150 and 210: accepted", accel_offset_compute(a, b, 150.0f, none, out) == ACCEL_OFFSET_OK &&
                                               accel_offset_compute(a, b, -210.0f, none, out) == ACCEL_OFFSET_OK);

    float const onEdge[3] = {0.0f, -1.0f, 0.0f};
    check("on its edge: rejected", accel_offset_compute(onEdge, b, 180.0f, none, out) == ACCEL_OFFSET_NOT_FLAT);
    float flipped[3] = {b[0], b[1], -b[2]};
    check("upside down in one step: rejected",
          accel_offset_compute(a, flipped, 180.0f, none, out) == ACCEL_OFFSET_NOT_FLAT);

    readings(0.0f, 0.0f, 0.200f, 0.0f, a, b);
    int32_t const big[2] = {150, 0};
    out[0] = 7;
    r = accel_offset_compute(a, b, 180.0f, big, out);
    check("beyond 300 mg: rejected, nothing written", r == ACCEL_OFFSET_TOO_LARGE && out[0] == 7);

    printf("%s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
