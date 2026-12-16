#include "imu_chip.h"

#include <stddef.h>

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

int16_t const (*imu_chip_raw(uint16_t *count, bool *overflowed))[6] {
    *count = 0U;
    *overflowed = false;
    return NULL;
}

void imu_chip_scale(float *accel_g_per_lsb, float *gyro_dps_per_lsb) {
    *accel_g_per_lsb = 0.0f;
    *gyro_dps_per_lsb = 0.0f;
}

uint32_t imu_chip_config_lost(uint8_t seen[2]) {
    seen[0] = 0U;
    seen[1] = 0U;
    return 0U;
}
