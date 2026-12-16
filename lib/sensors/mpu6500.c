#include "imu_chip.h"

#include "board.h"

#include "FreeRTOS.h"
#include "task.h"

/* afroflight32's IMU, on I2C2 (#27). Register map, WHO_AM_I and init
   sequence are from Betaflight's accgyro_mpu6500.c and accgyro_mpu.c.

   +-2000 dps / +-16 g, as on matek_h743. DLPF_CFG 0 is Betaflight's
   default: about 250 Hz gyro bandwidth, 8 kHz internally, divided to
   1 kHz by SMPLRT_DIV. aoa-boat-controller ran 41 Hz gyro and 5 Hz accel
   instead; which filter suits Helm is open (#49). */

#define MPU_RA_SMPLRT_DIV 0x19
#define MPU_RA_CONFIG 0x1A /* DLPF_CFG, bits[2:0] */
#define MPU_RA_GYRO_CONFIG 0x1B
#define MPU_RA_ACCEL_CONFIG 0x1C
#define MPU_RA_SIGNAL_PATH_RESET 0x68
#define MPU_RA_PWR_MGMT_1 0x6B
#define MPU_RA_WHO_AM_I 0x75
#define MPU_RA_ACCEL_XOUT_H 0x3B

/* 0x3B-0x48 in one burst: accel (6), temperature (2), gyro (6),
   high byte first. */
#define BURST_LEN 14

#define MPU6500_ADDR 0x68 /* 7-bit I2C address */
#define MPU6500_WHO_AM_I 0x70 /* MPU6500; an MPU9250 would answer 0x71 */

#define PWR_MGMT_1_RESET (1 << 7)
#define PWR_MGMT_1_CLK_PLL 0x01 /* CLKSEL=1: PLL with X-axis gyro reference */

/* GYRO_CONFIG/ACCEL_CONFIG bits 4:3: 3 is the largest range. */
#define GYRO_FS_SEL_2000DPS (0x03 << 3)
#define ACCEL_FS_SEL_16G (0x03 << 3)

#define DLPF_CFG_NORMAL 0x00
#define SMPLRT_DIV_1KHZ 0x07 /* 8kHz / (1 + 7) = 1kHz */

/* +-2000dps range: 2000.0/32768 dps per LSB -- same convention (and same
   physical result) as icm42688p.c's own GYRO_DPS_PER_LSB. */
#define GYRO_DPS_PER_LSB (2000.0f / 32768.0f)
/* +-16g range: 2048 LSB/g (Betaflight's own acc_1G = 512*4 for this
   exact range/chip). */
#define ACCEL_G_PER_LSB (1.0f / 2048.0f)

static int16_t combine_big_endian(uint8_t high, uint8_t low) {
    return (int16_t)(((uint16_t)high << 8) | low);
}

bool imu_chip_init(void) {
    board_i2c2_init();

    uint8_t whoAmI = 0;
    if (!board_i2c2_read_regs(MPU6500_ADDR, MPU_RA_WHO_AM_I, &whoAmI, 1) || whoAmI != MPU6500_WHO_AM_I) {
        return false;
    }

    /* Reset, reset signal paths, wake: Betaflight's order and delays. */
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_PWR_MGMT_1, PWR_MGMT_1_RESET)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_SIGNAL_PATH_RESET, 0x07)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_PWR_MGMT_1, 0x00)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_PWR_MGMT_1, PWR_MGMT_1_CLK_PLL)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(15));

    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_GYRO_CONFIG, GYRO_FS_SEL_2000DPS)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(15));
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_ACCEL_CONFIG, ACCEL_FS_SEL_16G)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(15));
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_CONFIG, DLPF_CFG_NORMAL)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(15));
    if (!board_i2c2_write_reg(MPU6500_ADDR, MPU_RA_SMPLRT_DIV, SMPLRT_DIV_1KHZ)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(100));

    return true;
}

/* Temperature: raw / 333.87 + 21 deg C (MPU-6500 register map, TEMP_OUT). */
#define TEMP_LSB_PER_DEGC 333.87f
#define TEMP_OFFSET_DEGC 21.0f

/* One sample per read, no FIFO yet (#85): the gyro is sampled at 50 Hz
   here, with what that costs a turn (#49). */
bool imu_chip_read(float accel_g[3], float gyro_dps[3], float *temp_c, uint16_t *samples) {
    *samples = 0U;
    uint8_t burst[BURST_LEN];
    if (!board_i2c2_read_regs(MPU6500_ADDR, MPU_RA_ACCEL_XOUT_H, burst, BURST_LEN)) {
        return false;
    }

    for (uint8_t axis = 0; axis < 3; ++axis) {
        int16_t const rawAccel = combine_big_endian(burst[axis * 2], burst[axis * 2 + 1]);
        int16_t const rawGyro = combine_big_endian(burst[8 + axis * 2], burst[9 + axis * 2]);
        accel_g[axis] = (float)rawAccel * ACCEL_G_PER_LSB;
        gyro_dps[axis] = (float)rawGyro * GYRO_DPS_PER_LSB;
    }
    *temp_c = (float)combine_big_endian(burst[6], burst[7]) / TEMP_LSB_PER_DEGC + TEMP_OFFSET_DEGC;

    return true;
}

float imu_chip_rate_hz(void) {
    return 0.0f;
}

/* No FIFO read yet (#85): no raw samples for the blackbox. */
int16_t const (*imu_chip_raw(uint16_t *count, bool *overflowed))[6] {
    *count = 0U;
    *overflowed = false;
    return NULL;
}

void imu_chip_scale(float *accel_g_per_lsb, float *gyro_dps_per_lsb) {
    *accel_g_per_lsb = ACCEL_G_PER_LSB;
    *gyro_dps_per_lsb = GYRO_DPS_PER_LSB;
}

uint32_t imu_chip_config_lost(uint8_t seen[2]) {
    seen[0] = 0U;
    seen[1] = 0U;
    return 0U;
}
