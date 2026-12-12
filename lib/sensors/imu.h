#ifndef HELM_IMU_H
#define HELM_IMU_H

#include <stdbool.h>

#include "FreeRTOS.h"
#include "task.h"

#include "sensors.h"

/* IMU module. Built when the board has one (HELM_HAS_IMU). The chip driver
   is chosen per board at build time behind imu_chip.h (icm42688p.c on
   matek_h743, mpu6500.c on afroflight32); this file is chip-independent.
   Without a working chip it reports FAILED, never an old or zeroed
   sample. */

/* Axes of a sample: the boat's own, not the chip's (#75). Gyro positive:
   roll right, bow up, turn right. Accel is specific force: at rest and
   level it reads (0, 0, -1) g, and bow up makes forward positive. */
enum { IMU_FORWARD, IMU_RIGHT, IMU_DOWN };

typedef struct {
    float accel_g[3];  /* g -- only meaningful when status is OK */
    float gyro_dps[3]; /* deg/s, bias removed -- only meaningful when status is OK */
    SensorStatus status;
    bool calibrated; /* `imu calibrate` has been run on this board */
    float temperature_c; /* the chip's own, deg C -- only meaningful when status is OK */
    /* The time accel_g and gyro_dps are the mean over, s, by the chip's
       measured rate: integrate with this, not the tick count. 0 when the
       chip gives one sample per read (afroflight32): then use the time
       between samples. */
    float dt_s;
} ImuSample;

typedef enum {
    IMU_CALIBRATE_OK,
    IMU_CALIBRATE_MOVING,
    IMU_CALIBRATE_TILTED, /* more than 30 deg from upright */
    IMU_CALIBRATE_NO_DATA,
    IMU_CALIBRATE_BAD_READING, /* a bias or gravity no working chip has */
    IMU_CALIBRATE_NOT_SAVED, /* measured, but a save was running: nothing set (#149) */
} ImuCalibrateResult;

/* Measures gyro bias and level together, saves and applies them. Blocks
   the calling task for about 2 s. The boat must be still and level. */
ImuCalibrateResult imu_calibrate(void);
char const *imu_calibrate_result_name(ImuCalibrateResult result);

/* Whether the bias in use was measured since boot (else the saved one). */
bool imu_bias_measured(void);
void imu_get_bias(float bias_dps[3]);

/* The chip's sample rate as measured against the board's clock, Hz; 0
   until 10 s of samples are in, and on a chip read one sample at a time. */
float imu_measured_rate_hz(void);

void imu_start(void);
void imu_get_latest(ImuSample *out);

/* One task to wake (a task notification) after every new sample, FAILED
   ones included, so it can follow each sample instead of polling. */
void imu_set_listener(TaskHandle_t task);

#endif /* HELM_IMU_H */
