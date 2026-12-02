#ifndef HELM_IMU_CHIP_H
#define HELM_IMU_CHIP_H

#include <stdbool.h>

/* Between imu.c and the chip file a board selects with custom_helm_imu:
   icm42688p.c (matek_h743, #26), mpu6500.c (afroflight32, #27) or
   imu_stub.c. Not public. lib/README.md explains why the selection is
   explicit. */

/* Starts the chip: reset, identity check, range and data rate. False if
   it didn't answer or isn't the expected chip. Called at start, and again
   while reads keep failing (#98). */
bool imu_chip_init(void);

/* Reads accel (g) and gyro (deg/s) in the chip's own axes, and the chip's
   temperature (deg C); imu.c turns them into boat axes and removes the
   bias. False on a bus failure or when the chip no longer looks
   configured: imu.c then reports FAILED, never an old or zeroed sample. */
bool imu_chip_read(float accel_g[3], float gyro_dps[3], float *temp_c);

#endif /* HELM_IMU_CHIP_H */
