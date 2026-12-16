#ifndef HELM_ATTITUDE_TASK_H
#define HELM_ATTITUDE_TASK_H

/* The attitude estimator running on the board (#49): attitude.c's filter
   fed every IMU sample, its settings from params (att.*). Built when the
   board wants it (HELM_FEATURE_ATTITUDE). */

typedef enum {
    ATTITUDE_STATUS_OK,
    /* Values not settled yet: just started, or restarted after a bad
       sample. Not for control. */
    ATTITUDE_STATUS_CONVERGING,
    /* Running, but `imu calibrate` was never run, so level is the chip's,
       not the boat's. Fine to look at, not for control (#50). */
    ATTITUDE_STATUS_UNCALIBRATED,
    /* No IMU samples. */
    ATTITUDE_STATUS_NO_IMU,
} AttitudeStatus;

typedef struct {
    float pitch_deg;      /* bow up positive */
    float roll_deg;       /* right side down positive */
    float pitch_rate_dps; /* the gyro about the boat's right axis: bow up positive */
    float roll_rate_dps;  /* about the forward axis: rolling right positive */
    float trust;          /* 0..1: how much the accelerometer counted last step */
    float up[3];          /* the estimate itself: "up" in boat axes, unit length (attitude.h) */
    AttitudeStatus status;
} AttitudeEstimate;

void attitude_start(void);
void attitude_get_latest(AttitudeEstimate *out);
char const *attitude_status_name(AttitudeStatus status);

#endif /* HELM_ATTITUDE_TASK_H */
