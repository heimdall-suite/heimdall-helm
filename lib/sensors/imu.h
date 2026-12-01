#ifndef HELM_IMU_H
#define HELM_IMU_H

#include <stdbool.h>

#include "sensors.h"

/* First concrete sensor built on sensors.h's shared status (issue #14's
   scaffolding). Onboard on both real boards today -- HELM_HAS_IMU is a
   compile-time hardware fact in board_features.h, not a deliberate
   HELM_FEATURE_* toggle (.docs/architecture/sensors.md's "Onboard vs.
   peripheral" section: presence here is "this board type always has the
   chip wired," same category as HELM_HAS_SBUS_UART, not a software
   budget decision). imu_start() and this whole module are gated on that
   flag directly, same idiom sport.c's whole-file #if HELM_HAS_SPORT_UART
   guard already uses.

   #14 built this module's plumbing only (task lifecycle, supervisor
   registration, the queue), same "table before source" split
   telemetry.c's #16 -> #17 used. Real chip decode is a per-board driver
   file behind imu_chip.h's internal contract, explicit-selected at
   build time (issue #26: icm42688p.c/matek_h743, issue #27: mpu6500.c/
   afroflight32 -- see lib/README.md's "more than one chip in a
   subsystem" section) -- imu.c itself stays chip-agnostic. A board
   whose chip init failed, or one still on the pre-#26/#27 stub.c
   placeholder, always reports SENSOR_STATUS_FAILED here, never a
   stale/zeroed sample dressed up as OK. */

/* Axes of a sample: the boat's own, not the chip's (#75). Gyro positive:
   roll right, bow up, turn right. Accel is specific force: at rest and
   level it reads (0, 0, -1) g, and bow up makes forward positive. */
enum { IMU_FORWARD, IMU_RIGHT, IMU_DOWN };

typedef struct {
    float accel_g[3];  /* g -- only meaningful when status is OK */
    float gyro_dps[3]; /* deg/s, bias removed -- only meaningful when status is OK */
    SensorStatus status;
    bool calibrated; /* `imu calibrate` has been run on this board */
} ImuSample;

typedef enum {
    IMU_CALIBRATE_OK,
    IMU_CALIBRATE_MOVING,
    IMU_CALIBRATE_TILTED, /* more than 30 deg from upright */
    IMU_CALIBRATE_NO_DATA,
    IMU_CALIBRATE_BAD_READING, /* a bias or gravity no working chip has */
    IMU_CALIBRATE_NOT_SAVED,
} ImuCalibrateResult;

/* Measures gyro bias and level together, saves and applies them. Blocks
   the calling task for about 2 s. The boat must be still and level. */
ImuCalibrateResult imu_calibrate(void);
char const *imu_calibrate_result_name(ImuCalibrateResult result);

/* Whether the bias in use was measured since boot (else the saved one). */
bool imu_bias_measured(void);
void imu_get_bias(float bias_dps[3]);

void imu_start(void);
void imu_get_latest(ImuSample *out);

#endif /* HELM_IMU_H */
