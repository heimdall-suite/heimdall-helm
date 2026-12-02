#include "baro_chip.h"

#include "board.h"

/* afroflight32's baro, on I2C2 with the IMU (0x76 vs the IMU's 0x68; the
   bus init is safe to call twice).

   Register map, chip ID 0x58 and the double-precision compensation are
   from aoa-boat-controller's BaroReader, a port of Bosch's reference
   driver (bmp280_compensate_T/P_double). Bosch's repository is gone, so it
   was checked against a public mirror of it and against Betaflight's and
   Adafruit's drivers, which use Bosch's equivalent fixed-point version. */

#define BMP280_ADDR 0x76
#define CHIP_ID_BMP280 0x58

#define REG_CALIB_START 0x88 /* 24 bytes, dig_T1..dig_P9 */
#define REG_CHIP_ID 0xD0
#define REG_CONFIG 0xF5
#define REG_CTRL_MEAS 0xF4
#define REG_PRESS_MSB 0xF7 /* 6-byte burst: press(3)+temp(3) */

/* ctrl_meas encodings (Bosch BMP280 datasheet section 4.3.4/4.3.5). */
#define CTRL_MEAS_SLEEP 0x00 /* mode=00 (sleep) -- config register writes only take effect here */
/* osrs_t x2, osrs_p x16, normal mode: highest pressure resolution;
   more temperature oversampling is below the noise. */
#define CTRL_MEAS_NORMAL_HIGH_RES 0x57
/* t_sb 1000 ms, IIR filter 16 (the strongest), I2C. One reading a second
   is all baro.c takes. */
#define CONFIG_FILTER16_STANDBY1S 0xB0

static uint16_t digT1;
static int16_t digT2, digT3;
static uint16_t digP1;
static int16_t digP2, digP3, digP4, digP5, digP6, digP7, digP8, digP9;
static int32_t tFine;

/* 24 bytes from 0x88, little-endian (datasheet table 21): dig_T1 (u16),
   dig_T2..T3 (s16), dig_P1 (u16), dig_P2..P9 (s16). */
static bool read_calibration(void) {
    uint8_t raw[24];
    if (!board_i2c2_read_regs(BMP280_ADDR, REG_CALIB_START, raw, sizeof(raw))) {
        return false;
    }

    digT1 = (uint16_t)raw[0] | ((uint16_t)raw[1] << 8);
    digT2 = (int16_t)((uint16_t)raw[2] | ((uint16_t)raw[3] << 8));
    digT3 = (int16_t)((uint16_t)raw[4] | ((uint16_t)raw[5] << 8));
    digP1 = (uint16_t)raw[6] | ((uint16_t)raw[7] << 8);
    digP2 = (int16_t)((uint16_t)raw[8] | ((uint16_t)raw[9] << 8));
    digP3 = (int16_t)((uint16_t)raw[10] | ((uint16_t)raw[11] << 8));
    digP4 = (int16_t)((uint16_t)raw[12] | ((uint16_t)raw[13] << 8));
    digP5 = (int16_t)((uint16_t)raw[14] | ((uint16_t)raw[15] << 8));
    digP6 = (int16_t)((uint16_t)raw[16] | ((uint16_t)raw[17] << 8));
    digP7 = (int16_t)((uint16_t)raw[18] | ((uint16_t)raw[19] << 8));
    digP8 = (int16_t)((uint16_t)raw[20] | ((uint16_t)raw[21] << 8));
    digP9 = (int16_t)((uint16_t)raw[22] | ((uint16_t)raw[23] << 8));

    return true;
}

bool baro_chip_init(void) {
    board_i2c2_init();

    uint8_t chipId = 0;
    if (!board_i2c2_read_regs(BMP280_ADDR, REG_CHIP_ID, &chipId, 1) || chipId != CHIP_ID_BMP280) {
        return false;
    }

    if (!read_calibration()) {
        return false;
    }

    /* Config only takes effect in sleep mode (datasheet 3.3.4): sleep,
       write config, then start normal mode. */
    if (!board_i2c2_write_reg(BMP280_ADDR, REG_CTRL_MEAS, CTRL_MEAS_SLEEP)) {
        return false;
    }
    if (!board_i2c2_write_reg(BMP280_ADDR, REG_CONFIG, CONFIG_FILTER16_STANDBY1S)) {
        return false;
    }
    if (!board_i2c2_write_reg(BMP280_ADDR, REG_CTRL_MEAS, CTRL_MEAS_NORMAL_HIGH_RES)) {
        return false;
    }

    return true;
}

/* bmp280_compensate_T_double. Sets tFine, so it must run before
   compensate_pressure() for each sample. */
static float compensate_temperature(int32_t adcT) {
    double const var1 = ((double)adcT / 16384.0 - (double)digT1 / 1024.0) * (double)digT2;
    double const var2 = (((double)adcT / 131072.0 - (double)digT1 / 8192.0) *
                          ((double)adcT / 131072.0 - (double)digT1 / 8192.0)) *
                         (double)digT3;
    tFine = (int32_t)(var1 + var2);
    return (float)((var1 + var2) / 5120.0);
}

/* bmp280_compensate_P_double, with its divide-by-zero guard. */
static float compensate_pressure(int32_t adcP) {
    double var1 = (double)tFine / 2.0 - 64000.0;
    double var2 = var1 * var1 * (double)digP6 / 32768.0;
    var2 = var2 + var1 * (double)digP5 * 2.0;
    var2 = (var2 / 4.0) + ((double)digP4 * 65536.0);
    var1 = ((double)digP3 * var1 * var1 / 524288.0 + (double)digP2 * var1) / 524288.0;
    var1 = (1.0 + var1 / 32768.0) * (double)digP1;
    if (var1 == 0.0) {
        return 0.0f;
    }
    double p = 1048576.0 - (double)adcP;
    p = (p - (var2 / 4096.0)) * 6250.0 / var1;
    var1 = (double)digP9 * p * p / 2147483648.0;
    var2 = p * (double)digP8 / 32768.0;
    p = p + (var1 + var2 + (double)digP7) / 16.0;
    return (float)p;
}

bool baro_chip_read(float *pressure_pa, float *temperature_c) {
    uint8_t raw[6];
    if (!board_i2c2_read_regs(BMP280_ADDR, REG_PRESS_MSB, raw, sizeof(raw))) {
        return false;
    }

    int32_t const adcP = ((int32_t)raw[0] << 12) | ((int32_t)raw[1] << 4) | (raw[2] >> 4);
    int32_t const adcT = ((int32_t)raw[3] << 12) | ((int32_t)raw[4] << 4) | (raw[5] >> 4);

    /* Temperature MUST be compensated first -- it sets tFine, which
       compensate_pressure() reads. */
    *temperature_c = compensate_temperature(adcT);
    *pressure_pa = compensate_pressure(adcP);

    return true;
}
