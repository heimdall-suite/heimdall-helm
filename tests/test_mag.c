/* PC tests for lib/sensors/mag.c (#180): finishing the flat turn moves
   the saved offset once per turn. The math itself is test_mag_cal.c's.
   mag.c and params.c are included, for their statics. */
#include "mag.c"
#include "params.c"

#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

/* No compass: the samples go straight to the flat turn. */
bool board_ext_i2c_init(uint8_t portIndex) {
    (void)portIndex;
    return false;
}

bool board_ext_i2c_probe(uint8_t devAddr) {
    (void)devAddr;
    return false;
}

bool board_ext_i2c_write_reg(uint8_t devAddr, uint8_t reg, uint8_t value) {
    (void)devAddr;
    (void)reg;
    (void)value;
    return false;
}

bool board_ext_i2c_read_regs(uint8_t devAddr, uint8_t reg, uint8_t *buf, uint8_t len) {
    (void)devAddr;
    (void)reg;
    (void)buf;
    (void)len;
    return false;
}

/* Two level turns, the circle's centre 3 uT forward and 2 uT right. */
static void turn(void) {
    for (int deg = 0; deg < 720; deg += 4) {
        float const a = (float)deg * 0.01745329f;
        float const boat[3] = {17.0f * cosf(a) + 3.0f, -17.0f * sinf(a) + 2.0f, 46.0f};
        mag_level_add(&level, boat);
    }
}

/* Within 0.01 uT, in nT, chip axes (forward = +Y, right = +X). */
static bool offset_is(int32_t x, int32_t y) {
    uint32_t gotX = 0U;
    uint32_t gotY = 0U;
    param_get_u32(PARAM_MAG_OFF_X, &gotX);
    param_get_u32(PARAM_MAG_OFF_Y, &gotY);
    return labs((long)((int32_t)gotX - x)) <= 10 && labs((long)((int32_t)gotY - y)) <= 10;
}

int main(void) {
    float shift[3];
    params_init();
    mag_start();

    check("no turn before a calibration", !mag_level_turn_start());
    param_set_u32(PARAM_MAG_CALIBRATED, 1U);
    check("finish with no turn started: refused", mag_level_turn_finish(shift) == MAG_CAL_TOO_FEW && offset_is(0, 0));

    check("a turn starts", mag_level_turn_start());
    turn();
    s_writing = true; /* a save running */
    check("finish during a save: busy, nothing set", mag_level_turn_finish(shift) == MAG_CAL_BUSY && offset_is(0, 0));
    s_writing = false;
    check("finished again after it: the offset moves", mag_level_turn_finish(shift) == MAG_CAL_OK && offset_is(2000, 3000));
    check("the same turn finished twice: refused, the offset stays",
          mag_level_turn_finish(shift) == MAG_CAL_TOO_FEW && offset_is(2000, 3000));

    mag_level_turn_start();
    turn();
    mag_level_turn_cancel();
    check("finish after cancel: refused", mag_level_turn_finish(shift) == MAG_CAL_TOO_FEW && offset_is(2000, 3000));

    printf(failures ? "FAILED: %d\n" : "All mag tests passed.\n", failures);
    return failures ? 1 : 0;
}
