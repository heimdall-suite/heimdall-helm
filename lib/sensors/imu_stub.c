#include "imu_chip.h"

/* imu_chip.h for a board without an IMU driver (nexus_xr): always fails,
   so the IMU reports FAILED. The default custom_helm_imu. */

bool imu_chip_init(void) {
    return false;
}

bool imu_chip_read(float accel_g[3], float gyro_dps[3], float *temp_c) {
    (void)accel_g;
    (void)gyro_dps;
    (void)temp_c;
    return false;
}
