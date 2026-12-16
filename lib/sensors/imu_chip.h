#ifndef HELM_IMU_CHIP_H
#define HELM_IMU_CHIP_H

#include <stdbool.h>
#include <stdint.h>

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
   bias. A chip with a FIFO (icm42688p.c) gives the mean of every sample
   since the last read, and their number in *samples: the mean times the
   time they span is exactly the angle turned, which one sample isn't. A
   chip read one sample at a time gives *samples = 0. False on a bus
   failure, when there was no new sample, or when the chip no longer looks
   configured: imu.c then reports FAILED, never an old or zeroed sample. */
bool imu_chip_read(float accel_g[3], float gyro_dps[3], float *temp_c, uint16_t *samples);

/* The chip's sample rate as configured, Hz; 0 for a chip read one sample
   at a time. Its own oscillator sets the real rate, which imu.c measures
   against the board's clock. */
float imu_chip_rate_hz(void);

/* The last successful read's samples as the chip gave them, for the
   blackbox (#43): chip axes, accel x y z then gyro x y z, in LSB (see
   imu_chip_scale()), oldest first, *count of them. A sample the chip
   marked empty or sent garbled is all INT16_MIN, in its place.
   *overflowed: the chip's FIFO was full, so samples were lost before
   these. Valid until the next read. *count = 0 on a chip without a FIFO. */
int16_t const (*imu_chip_raw(uint16_t *count, bool *overflowed))[6];

/* What one LSB of imu_chip_raw()'s values is. */
void imu_chip_scale(float *accel_g_per_lsb, float *gyro_dps_per_lsb);

/* How often since boot a read found the chip no longer configured and
   started it again (#98, #175), and the two config registers it read the
   last time (chip-specific). 0 on a chip that doesn't check. */
uint32_t imu_chip_config_lost(uint8_t seen[2]);

#endif /* HELM_IMU_CHIP_H */
