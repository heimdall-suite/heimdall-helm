#ifndef HELM_IMU_H
#define HELM_IMU_H

#include <stdbool.h>
#include <stdint.h>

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
    IMU_CALIBRATE_NO_FIRST_STEP, /* `imu accel 2` without `imu accel 1` */
    IMU_CALIBRATE_NOT_TURNED,    /* `imu accel`: not turned about 180 deg between the steps */
} ImuCalibrateResult;

/* Measures gyro bias and level together, saves and applies them. Blocks
   the calling task for about 2 s. The boat must be still and level. */
ImuCalibrateResult imu_calibrate(void);
char const *imu_calibrate_result_name(ImuCalibrateResult result);

/* Accelerometer offset (#173), on the bench, before `imu calibrate`.
   Step 1: board flat and still. Then turn it about 180 degrees on the same
   spot. Step 2: still again; sets imu.acc.x/y (not saved yet) and
   imu.calibrated = 0, since the level was measured with the old offset.
   Each step blocks the caller about 2 s. report: filled by step 2. */
typedef struct {
    float turnedDeg;     /* the gyro's turn between the steps */
    int32_t offsetMg[2]; /* the new offset, chip X and Y */
} ImuAccelReport;
ImuCalibrateResult imu_accel_step(uint8_t step, ImuAccelReport *report);
void imu_get_accel_offset_mg(int32_t offset_mg[2]);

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

/* The blackbox's tap (#43): called from the IMU task after every good
   read with the chip's raw samples (imu_chip.h: chip axes, LSB, bad ones
   INT16_MIN). first: the first one's number, counting every sample since
   boot. overflowed: samples were lost before these. Must be quick and
   must not block. NULL to stop. */
typedef void (*ImuRawListener)(uint32_t first, int16_t const (*raw)[6], uint16_t count, bool overflowed);
void imu_set_raw_listener(ImuRawListener listener);

/* For a log's header: what an LSB of the raw samples is, the rotation
   from chip to boat axes in use, and the gyro bias in use (deg/s, chip
   axes). */
void imu_raw_scale(float *accel_g_per_lsb, float *gyro_dps_per_lsb);
float imu_rate_hz(void); /* as configured; imu_measured_rate_hz() is the real one */
/* imu_chip_config_lost(): restarts after the chip lost its config. */
uint32_t imu_config_lost(uint8_t seen[2]);
void imu_get_rotation(float rotation[3][3], bool *calibrated);

#endif /* HELM_IMU_H */
