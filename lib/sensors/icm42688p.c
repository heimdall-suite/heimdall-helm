#include "imu_chip.h"

#include "board.h"

#include "FreeRTOS.h"
#include "task.h"

/* matek_h743's IMU, on SPI1 (#26). Register map, WHO_AM_I, range and
   data rate settings and scale factors are from aoa-boat-controller's
   ImuReader, taken from Betaflight's accgyro_spi_icm426xx.c, and checked
   against its current source and Rotorflight's copy.

   Less than those drivers set up, as in ImuReader: no anti-alias filter
   setting (the default is far above Helm's 50 Hz reads), no interrupt
   pin (imu.c polls) and no calibration (imu.c does it, #75). */

/* All in register bank 0, the default; nothing changes bank. */
#define REG_DEVICE_CONFIG 0x11 /* soft reset */
#define REG_PWR_MGMT0 0x4E
#define REG_GYRO_CONFIG0 0x4F
#define REG_ACCEL_CONFIG0 0x50
#define REG_WHO_AM_I 0x75

/* Temperature (0x1D), accel (0x1F) and gyro (0x25) follow each other,
   high byte first: one burst reads all three, as both references do. */
#define REG_TEMP_DATA1 0x1D
#define BURST_LEN 14 /* 2 (temp) + 6 (accel) + 6 (gyro) */

#define DEVICE_CONFIG_SOFT_RESET_BIT (1 << 0)

/* PWR_MGMT0: bits[1:0] accel mode, bits[3:2] gyro mode (11 = Low Noise). */
#define PWR_MGMT0_ACCEL_MODE_LN (0x03 << 0)
#define PWR_MGMT0_GYRO_MODE_LN (0x03 << 2)
#define PWR_MGMT0_IDLE 0x00
#define PWR_MGMT0_LN_BOTH (PWR_MGMT0_ACCEL_MODE_LN | PWR_MGMT0_GYRO_MODE_LN)

/* GYRO_CONFIG0/ACCEL_CONFIG0: bits 7:5 range, bits 3:0 data rate.
   FS_SEL 0 is the largest range on the 42688P, +-2000 dps / +-16 g (other
   chips of the family need 1). ODR 6 is 1 kHz. */
#define FULL_SCALE_MAX (0x00 << 5)
#define ODR_1KHZ 0x06
#define CONFIG_MAX_RANGE_1KHZ (FULL_SCALE_MAX | ODR_1KHZ)

#define WHO_AM_I_ICM42688P 0x47

/* +-2000dps range: 2000.0/32768 dps per LSB. */
#define GYRO_DPS_PER_LSB (2000.0f / 32768.0f)
/* +-16g range: 2048 LSB/g. */
#define ACCEL_G_PER_LSB (1.0f / 2048.0f)

static int16_t combine_big_endian(uint8_t high, uint8_t low) {
    return (int16_t)(((uint16_t)high << 8) | low);
}

/* Every this many reads, check that the chip is still configured: after a
   reset of its own (brownout, ESD) it answers, with its sensors off (#98). */
#define CONFIG_CHECK_EVERY_READS 50U

static uint8_t readsSinceCheck;

bool imu_chip_init(void) {
    board_imu_spi_init();

    /* Reset, then sensors off before configuring, as both references. */
    if (!board_imu_spi_write_reg(REG_DEVICE_CONFIG, DEVICE_CONFIG_SOFT_RESET_BIT)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(1)); /* power-on/reset settling time */
    if (!board_imu_spi_write_reg(REG_PWR_MGMT0, PWR_MGMT0_IDLE)) {
        return false;
    }

    /* WHO_AM_I: up to 20 tries, 1 ms apart, as both references. */
    bool detected = false;
    for (uint8_t attempt = 0; attempt < 20; ++attempt) {
        vTaskDelay(pdMS_TO_TICKS(1));
        uint8_t whoAmI = 0;
        if (board_imu_spi_read_regs(REG_WHO_AM_I, &whoAmI, 1) && whoAmI == WHO_AM_I_ICM42688P) {
            detected = true;
            break;
        }
    }
    if (!detected) {
        return false;
    }

    /* Sensors on (low noise) before setting range and rate: the chip only
       takes them while on. */
    if (!board_imu_spi_write_reg(REG_PWR_MGMT0, PWR_MGMT0_LN_BOTH)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(1));

    if (!board_imu_spi_write_reg(REG_GYRO_CONFIG0, CONFIG_MAX_RANGE_1KHZ)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(15)); /* settling after a rate change */
    if (!board_imu_spi_write_reg(REG_ACCEL_CONFIG0, CONFIG_MAX_RANGE_1KHZ)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(15));

    readsSinceCheck = 0U;
    return true;
}

/* Temperature: raw / 132.48 + 25 deg C (datasheet, TEMP_DATA). */
#define TEMP_LSB_PER_DEGC 132.48f
#define TEMP_OFFSET_DEGC 25.0f

bool imu_chip_read(float accel_g[3], float gyro_dps[3], float *temp_c) {
    if (++readsSinceCheck >= CONFIG_CHECK_EVERY_READS) {
        readsSinceCheck = 0U;
        uint8_t check[2]; /* PWR_MGMT0, GYRO_CONFIG0 */
        if (!board_imu_spi_read_regs(REG_PWR_MGMT0, check, sizeof(check)) || check[0] != PWR_MGMT0_LN_BOTH ||
            check[1] != CONFIG_MAX_RANGE_1KHZ) {
            return false;
        }
    }

    uint8_t burst[BURST_LEN];
    if (!board_imu_spi_read_regs(REG_TEMP_DATA1, burst, BURST_LEN)) {
        return false;
    }

    for (uint8_t axis = 0; axis < 3; ++axis) {
        int16_t const rawAccel = combine_big_endian(burst[2 + axis * 2], burst[3 + axis * 2]);
        int16_t const rawGyro = combine_big_endian(burst[8 + axis * 2], burst[9 + axis * 2]);
        accel_g[axis] = (float)rawAccel * ACCEL_G_PER_LSB;
        gyro_dps[axis] = (float)rawGyro * GYRO_DPS_PER_LSB;
    }
    *temp_c = (float)combine_big_endian(burst[0], burst[1]) / TEMP_LSB_PER_DEGC + TEMP_OFFSET_DEGC;

    /* A floating MISO line reads all ones or all zeros. */
    bool allSame = true;
    for (uint8_t i = 1; i < BURST_LEN && allSame; ++i) {
        allSame = burst[i] == burst[0];
    }
    return !(allSame && (burst[0] == 0x00U || burst[0] == 0xFFU));
}
