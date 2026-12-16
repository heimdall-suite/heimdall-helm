#include "accel_offset.h"

#include <math.h>

/* cos(30 deg), as `imu calibrate`: the board lies on its back. The surface
   may slope: turned on it, the board turns about the chip's Z either way,
   and the surface's tilt still changes sign. */
#define FLAT_Z_G 0.866f

static int32_t round_mg(float g) {
    float const mg = g * 1000.0f;
    return (int32_t)(mg < 0.0f ? mg - 0.5f : mg + 0.5f);
}

AccelOffsetResult accel_offset_compute(float const first[3], float const second[3], float turnedDeg,
                                       int32_t const inUseMg[2], int32_t outMg[2]) {
    if (fabsf(first[2]) < FLAT_Z_G || fabsf(second[2]) < FLAT_Z_G || first[2] * second[2] < 0.0f) {
        return ACCEL_OFFSET_NOT_FLAT;
    }
    float const turned = fabsf(turnedDeg);
    if (turned < 150.0f || turned > 210.0f) {
        return ACCEL_OFFSET_NOT_TURNED;
    }

    /* What's left of the offset: two readings always split into an
       offset and an equal and opposite tilt, so a moved board can't be
       told from them; the steps ask for the same spot. */
    int32_t next[2];
    for (int i = 0; i < 2; i++) {
        next[i] = inUseMg[i] + round_mg(0.5f * (first[i] + second[i]));
        if (next[i] > ACCEL_OFFSET_MAX_MG || next[i] < -ACCEL_OFFSET_MAX_MG) {
            return ACCEL_OFFSET_TOO_LARGE;
        }
    }
    outMg[0] = next[0];
    outMg[1] = next[1];
    return ACCEL_OFFSET_OK;
}

char const *accel_offset_result_name(AccelOffsetResult result) {
    switch (result) {
    case ACCEL_OFFSET_OK:
        return "ok";
    case ACCEL_OFFSET_NOT_FLAT:
        return "REJECTED -- more than 30 degrees from flat";
    case ACCEL_OFFSET_NOT_TURNED:
        return "REJECTED -- not turned 180 degrees (150-210) between the steps";
    case ACCEL_OFFSET_TOO_LARGE:
        return "REJECTED -- larger than any chip's offset";
    }
    return "FAILED";
}
