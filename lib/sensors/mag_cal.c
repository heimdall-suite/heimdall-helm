#include "mag_cal.h"

#include <math.h>

#define MIN_HORIZONTAL_UT 2.0f
#define MIN_BOW_HORIZONTAL 0.1f /* cos of ~84 deg */
#define DEG_PER_RAD 57.29578f

void mag_cal_start(MagCal *cal) {
    for (int i = 0; i < 3; i++) {
        cal->min[i] = INFINITY;
        cal->max[i] = -INFINITY;
    }
    cal->samples = 0U;
}

void mag_cal_add(MagCal *cal, float const field_ut[3]) {
    for (int i = 0; i < 3; i++) {
        if (!isfinite(field_ut[i])) {
            return;
        }
    }
    for (int i = 0; i < 3; i++) {
        cal->min[i] = field_ut[i] < cal->min[i] ? field_ut[i] : cal->min[i];
        cal->max[i] = field_ut[i] > cal->max[i] ? field_ut[i] : cal->max[i];
    }
    cal->samples++;
}

static void spans(MagCal const *cal, float span[3], float *largest, float *smallest) {
    *largest = 0.0f;
    *smallest = INFINITY;
    for (int i = 0; i < 3; i++) {
        span[i] = cal->samples > 0U ? cal->max[i] - cal->min[i] : 0.0f;
        *largest = span[i] > *largest ? span[i] : *largest;
        *smallest = span[i] < *smallest ? span[i] : *smallest;
    }
}

uint8_t mag_cal_coverage_pct(MagCal const *cal) {
    float span[3];
    float largest;
    float smallest;
    spans(cal, span, &largest, &smallest);
    if (largest < 2.0f * MAG_CAL_MIN_RADIUS_UT) {
        return 0U;
    }
    return (uint8_t)(100.0f * smallest / largest);
}

MagCalResult mag_cal_finish(MagCal const *cal, float offset_ut[3], float scale[3]) {
    if (cal->samples < MAG_CAL_MIN_SAMPLES) {
        return MAG_CAL_TOO_FEW;
    }
    float span[3];
    float largest;
    float smallest;
    spans(cal, span, &largest, &smallest);
    float const radius = (span[0] + span[1] + span[2]) / 6.0f;
    if (radius < MAG_CAL_MIN_RADIUS_UT || radius > MAG_CAL_MAX_RADIUS_UT) {
        return MAG_CAL_FIELD_RANGE;
    }
    if (mag_cal_coverage_pct(cal) < MAG_CAL_MIN_COVERAGE_PCT) {
        return MAG_CAL_NOT_TURNED;
    }
    for (int i = 0; i < 3; i++) {
        offset_ut[i] = (cal->max[i] + cal->min[i]) * 0.5f;
        scale[i] = 2.0f * radius / span[i];
    }
    return MAG_CAL_OK;
}

static float dot(float const a[3], float const b[3]) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

bool mag_heading_deg(float const field_boat[3], float const up[3], float *heading_deg) {
    float const down[3] = {-up[0], -up[1], -up[2]};

    /* The bow, flattened onto the horizontal. */
    float bow[3] = {1.0f - down[0] * down[0], -down[0] * down[1], -down[0] * down[2]};
    float const bowLength = sqrtf(dot(bow, bow));
    if (bowLength < MIN_BOW_HORIZONTAL) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        bow[i] /= bowLength;
    }
    /* Starboard, horizontal: down x bow. */
    float const starboard[3] = {down[1] * bow[2] - down[2] * bow[1], down[2] * bow[0] - down[0] * bow[2],
                                down[0] * bow[1] - down[1] * bow[0]};

    float const ahead = dot(field_boat, bow);
    float const right = dot(field_boat, starboard);
    if (ahead * ahead + right * right < MIN_HORIZONTAL_UT * MIN_HORIZONTAL_UT) {
        return false;
    }
    /* North to the right of the bow means the bow points west of it. */
    float h = DEG_PER_RAD * atan2f(-right, ahead);
    if (h < 0.0f) {
        h += 360.0f;
    }
    if (h >= 360.0f) {
        h -= 360.0f;
    }
    *heading_deg = h;
    return true;
}
