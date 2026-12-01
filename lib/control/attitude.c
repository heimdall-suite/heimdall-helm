#include "attitude.h"

#include <math.h>

#define RAD_PER_DEG 0.01745329252f
#define DEG_PER_RAD 57.2957795f
#define MAX_DT_S 0.1f
/* Accel time needed before the first angle is shown: with the engine
   running, one sample says little. */
#define START_S 0.2f

enum { FORWARD, RIGHT, DOWN };

void attitude_init(Attitude *a) {
    *a = (Attitude){0};
}

static float length(float const v[3]) {
    return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

/* 1 up to `full`, 0 from `zero`, straight line between. */
static float gate(float value, float full, float zero) {
    float const v = fabsf(value);
    if (v <= full) {
        return 1.0f;
    }
    return v >= zero ? 0.0f : (zero - v) / (zero - full);
}

static bool plausible(float const v[3], float limit) {
    /* Written so that NaN fails it. */
    return fabsf(v[0]) <= limit && fabsf(v[1]) <= limit && fabsf(v[2]) <= limit;
}

AttitudeResult attitude_update(Attitude *a, AttitudeConfig const *config, float const gyro_dps[3],
                               float const accel_g[3], float dt_s) {
    AttitudeResult result = {0};
    if (!(dt_s > 0.0f && dt_s <= MAX_DT_S) || !plausible(gyro_dps, 2500.0f) || !plausible(accel_g, 20.0f)) {
        attitude_init(a);
        return result;
    }

    if (!a->started) {
        for (int i = 0; i < 3; i++) {
            a->accel[i] = accel_g[i];
        }
        a->yaw_dps = gyro_dps[DOWN];
        a->started = true;
    }
    /* First-order low-pass. With the sampling slower than the filter,
       k stays below 1 and it passes nearly everything through. */
    float const rc = 1.0f / (6.2831853f * config->lowpass_hz);
    float const k = dt_s / (rc + dt_s);
    for (int i = 0; i < 3; i++) {
        a->accel[i] += k * (accel_g[i] - a->accel[i]);
    }
    a->yaw_dps += k * (gyro_dps[DOWN] - a->yaw_dps);

    /* Turn "up" opposite to the boat: up' = up x rate. */
    float const w[3] = {gyro_dps[0] * RAD_PER_DEG, gyro_dps[1] * RAD_PER_DEG, gyro_dps[2] * RAD_PER_DEG};
    float up[3] = {
        a->up[0] + dt_s * (a->up[1] * w[2] - a->up[2] * w[1]),
        a->up[1] + dt_s * (a->up[2] * w[0] - a->up[0] * w[2]),
        a->up[2] + dt_s * (a->up[0] * w[1] - a->up[1] * w[0]),
    };

    /* Both gates multiplied: a moderate turn with some chop counts as
       worse than either. Magnitude is taken after the low-pass, or engine
       vibration alone would close it. */
    float const magnitude = length(a->accel);
    result.trust = gate(magnitude - 1.0f, config->accel_full_g, config->accel_zero_g) *
                   gate(a->yaw_dps, config->turn_full_dps, config->turn_zero_dps);

    if (result.trust > 0.0f) {
        /* Until tau_s of accel has been seen, use all of it equally, so a
           restart doesn't take several tau to come right. */
        if (a->age_s < config->tau_s) {
            a->age_s += result.trust * dt_s;
        }
        float const tau = a->age_s < config->tau_s ? a->age_s : config->tau_s;
        float const c = result.trust * dt_s / (tau > dt_s ? tau : dt_s);
        for (int i = 0; i < 3; i++) {
            up[i] += c * (a->accel[i] / magnitude - up[i]);
        }
    }

    float const n = length(up);
    if (n > 0.0f) {
        for (int i = 0; i < 3; i++) {
            a->up[i] = up[i] / n;
        }
    }

    result.valid = a->age_s >= START_S || (config->tau_s < START_S && a->age_s >= config->tau_s);
    result.pitch_deg = DEG_PER_RAD * atan2f(a->up[FORWARD], sqrtf(a->up[RIGHT] * a->up[RIGHT] + a->up[DOWN] * a->up[DOWN]));
    result.roll_deg = DEG_PER_RAD * atan2f(-a->up[RIGHT], -a->up[DOWN]);
    return result;
}
