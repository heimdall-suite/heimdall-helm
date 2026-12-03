#include "board_features.h"

#if HELM_HAS_EXT_I2C

#include "ist8310.h"

#include "board.h"

/* Registers, from the IST8310 datasheet and ArduPilot's
   AP_Compass_IST8310 (the one used with these Holybro modules). */
#define REG_WHO_AM_I 0x00U
#define REG_STAT1 0x02U /* bit 0: data ready; then X, Y, Z, each low byte first */
#define REG_CNTL1 0x0AU
#define REG_CNTL2 0x0BU
#define REG_AVGCNTL 0x41U
#define REG_PDCNTL 0x42U

#define CNTL1_SINGLE_MEASUREMENT 0x01U
#define CNTL2_SOFT_RESET 0x01U
#define STAT1_DATA_READY 0x01U
/* 16 samples averaged: bits 2-0 for X and Z, bits 5-3 for Y. Less noise,
   still well under 10 ms per measurement. */
#define AVGCNTL_16_SAMPLES 0x24U
/* Pulse duration "normal", what the datasheet asks for. */
#define PDCNTL_NORMAL 0xC0U

#define UT_PER_COUNT 0.3f

bool ist8310_reset(uint8_t addr) {
    return board_ext_i2c_write_reg(addr, REG_CNTL2, CNTL2_SOFT_RESET);
}

bool ist8310_configure(uint8_t addr) {
    uint8_t id = 0;
    if (!board_ext_i2c_read_regs(addr, REG_WHO_AM_I, &id, 1) || id != IST8310_WHO_AM_I_VALUE) {
        return false;
    }
    return board_ext_i2c_write_reg(addr, REG_AVGCNTL, AVGCNTL_16_SAMPLES) &&
           board_ext_i2c_write_reg(addr, REG_PDCNTL, PDCNTL_NORMAL);
}

bool ist8310_trigger(uint8_t addr) {
    return board_ext_i2c_write_reg(addr, REG_CNTL1, CNTL1_SINGLE_MEASUREMENT);
}

Ist8310Read ist8310_read(uint8_t addr, float field_ut[3]) {
    uint8_t buf[7]; /* STAT1, then XL XH YL YH ZL ZH */
    if (!board_ext_i2c_read_regs(addr, REG_STAT1, buf, sizeof(buf))) {
        return IST8310_READ_FAILED;
    }
    if ((buf[0] & STAT1_DATA_READY) == 0U) {
        return IST8310_READ_NOT_READY;
    }
    for (int axis = 0; axis < 3; axis++) {
        int16_t const raw = (int16_t)((uint16_t)buf[1 + 2 * axis] | ((uint16_t)buf[2 + 2 * axis] << 8));
        field_ut[axis] = (float)raw * UT_PER_COUNT;
    }
    return IST8310_READ_OK;
}

#endif /* HELM_HAS_EXT_I2C */
