#ifndef HELM_ATTITUDE_H
#define HELM_ATTITUDE_H

#include <stdbool.h>

/* Pitch and roll from gyro and accel (#49). Plain math: no FreeRTOS, HAL
   or params in here, so that tests/test_attitude.c can run it on a PC.

   Same axes and signs as ImuSample (lib/sensors/imu.h): forward, right,
   down. Gyro positive: roll right, bow up, turn right. Accel is specific
   force, level = (0, 0, -1) g.

   The state is one vector, "up" as seen from the boat. The gyro turns it,
   and the accel pulls it slowly towards what it measures. Integrating
   pitch and roll one by one instead would be wrong as soon as the boat
   turns while heeled. */
typedef struct {
    float tau_s;          /* how slowly accel corrects the gyro */
    float lowpass_hz;     /* on accel, and on the yaw rate in the trust gate */
    float accel_full_g;   /* |accel| this close to 1 g: trusted fully */
    float accel_zero_g;   /* this far or further: not at all */
    float turn_full_dps;  /* yaw rate up to this: trusted fully */
    float turn_zero_dps;  /* from this: not at all */
} AttitudeConfig;

typedef struct {
    float up[3];
    float accel[3]; /* low-passed */
    float yaw_dps;  /* low-passed */
    float age_s;    /* accel time behind `up`, until it passes tau_s */
    bool started;
} Attitude;

typedef struct {
    float pitch_deg; /* bow up positive */
    float roll_deg;  /* right side down positive */
    float trust;     /* 0..1, how much accel counted in this step */
    bool valid;
} AttitudeResult;

void attitude_init(Attitude *a);

/* One sample. Anything that can't be a measurement (NaN, an impossible
   dt) restarts the estimate and gives valid = false. */
AttitudeResult attitude_update(Attitude *a, AttitudeConfig const *config, float const gyro_dps[3],
                               float const accel_g[3], float dt_s);

#endif /* HELM_ATTITUDE_H */
