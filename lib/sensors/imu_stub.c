#include "imu_chip.h"

/* imu_chip.h for a board without an IMU driver (nexus_xr): always fails,
   so the IMU reports FAILED. The default custom_helm_imu. */

bool imu_chip_init(void) {
    return false;
}

bool imu_chip_read(float accel_g[3], float gyro_dps[3], float *temp_c, uint16_t *samples) {
    (void)accel_g;
    (void)gyro_dps;
    (void)temp_c;
    *samples = 0U;
    return false;
}

float imu_chip_rate_hz(void) {
    return 0.0f;
}
