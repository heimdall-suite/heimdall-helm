/* PC tests for lib/sensors/ist8310.c against a fake I2C bus: a register
   file per address, plus switches that make the bus fail. Values from
   the IST8310 datasheet: ID 0x10, 0.3 uT per count, little-endian. */
#include "ist8310.c"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

/* The fake bus: one chip at chipAddr. */
static uint8_t chipAddr = 0x0E;
static uint8_t regs[256];
static bool busFails;
static uint8_t lastWriteReg, lastWriteValue;
static int writes;

bool board_ext_i2c_init(uint8_t portIndex) {
    return portIndex == 7;
}

bool board_ext_i2c_probe(uint8_t devAddr) {
    return !busFails && devAddr == chipAddr;
}

bool board_ext_i2c_write_reg(uint8_t devAddr, uint8_t reg, uint8_t value) {
    if (busFails || devAddr != chipAddr) {
        return false;
    }
    regs[reg] = value;
    lastWriteReg = reg;
    lastWriteValue = value;
    writes++;
    return true;
}

bool board_ext_i2c_read_regs(uint8_t devAddr, uint8_t reg, uint8_t *buf, uint8_t len) {
    if (busFails || devAddr != chipAddr) {
        return false;
    }
    memcpy(buf, &regs[reg], len);
    return true;
}

static void reset_bus(void) {
    memset(regs, 0, sizeof(regs));
    regs[0x00] = IST8310_WHO_AM_I_VALUE;
    busFails = false;
    writes = 0;
}

static bool near(float a, float b) {
    return fabsf(a - b) < 0.001f;
}

static void set_sample(int16_t x, int16_t y, int16_t z, bool ready) {
    int16_t const v[3] = {x, y, z};
    regs[0x02] = ready ? 0x01 : 0x00;
    for (int i = 0; i < 3; i++) {
        regs[0x03 + 2 * i] = (uint8_t)((uint16_t)v[i] & 0xFFU);
        regs[0x04 + 2 * i] = (uint8_t)((uint16_t)v[i] >> 8);
    }
}

static void test_configure(void) {
    reset_bus();
    check("reset writes CNTL2 = 1", ist8310_reset(0x0E) && lastWriteReg == 0x0B && lastWriteValue == 0x01);
    check("configure: ID ok", ist8310_configure(0x0E));
    check("16-sample averaging, normal pulse", regs[0x41] == 0x24 && regs[0x42] == 0xC0);
    check("trigger writes CNTL1 = 1", ist8310_trigger(0x0E) && regs[0x0A] == 0x01);

    reset_bus();
    regs[0x00] = 0x48;
    check("wrong ID: refused, nothing written", !ist8310_configure(0x0E) && writes == 0);

    reset_bus();
    check("nothing at 0x0C", !ist8310_reset(0x0C) && !ist8310_configure(0x0C));

    reset_bus();
    busFails = true;
    check("bus failing: configure false", !ist8310_configure(0x0E));
}

static void test_read(void) {
    float f[3] = {99.0f, 99.0f, 99.0f};

    reset_bus();
    set_sample(100, -200, 32767, true);
    check("read OK", ist8310_read(0x0E, f) == IST8310_READ_OK);
    check("0.3 uT per count, signed, each axis", near(f[0], 30.0f) && near(f[1], -60.0f) && near(f[2], 9830.1f));

    set_sample(-32768, 1, 0, true);
    check("full negative scale", ist8310_read(0x0E, f) == IST8310_READ_OK && near(f[0], -9830.4f) &&
                                     near(f[1], 0.3f) && near(f[2], 0.0f));

    float g[3] = {7.0f, 7.0f, 7.0f};
    set_sample(100, 100, 100, false);
    check("not ready: result says so, values untouched",
          ist8310_read(0x0E, g) == IST8310_READ_NOT_READY && g[0] == 7.0f && g[1] == 7.0f && g[2] == 7.0f);

    set_sample(100, 100, 100, true);
    busFails = true;
    check("bus failure: FAILED, values untouched", ist8310_read(0x0E, g) == IST8310_READ_FAILED && g[0] == 7.0f);
}

int main(void) {
    test_configure();
    test_read();
    printf("%s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
