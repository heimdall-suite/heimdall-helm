#include "radio_cfg_actions.h"

#include "board_features.h"

/* The firmware's actions (#180): the compass calibration and flat turn,
   as `mag calibrate` and `mag level` on the CLI. Runs in the radio config
   task. The PC tests link their own instead. */

#if HELM_FEATURE_RADIO_CFG

#include "radio_cfg.h"

#include <math.h>
#include <string.h>

#if HELM_HAS_EXT_I2C && HELM_FEATURE_PARAMS_PERSIST
#include "mag.h"

bool radio_cfg_actions_available(void) {
    return true;
}

uint8_t radio_cfg_action_run(uint8_t action, uint8_t *result) {
    /* Off the stack: the radio config task's is small. */
    static float offset[3];
    static float soft[3][3];
    *result = RADIO_ACTION_OK;
    switch (action) {
    case RADIO_ACTION_MAG_CAL_START:
        mag_calibrate_start();
        break;
    case RADIO_ACTION_MAG_CAL_FINISH:
        *result = (uint8_t)mag_calibrate_finish(offset, soft);
        break;
    case RADIO_ACTION_MAG_CAL_CANCEL:
        mag_calibrate_cancel();
        break;
    case RADIO_ACTION_MAG_LEVEL_START:
        *result = mag_level_turn_start() ? RADIO_ACTION_OK : RADIO_ACTION_NOT_CALIBRATED;
        break;
    case RADIO_ACTION_MAG_LEVEL_FINISH:
        *result = (uint8_t)mag_level_turn_finish(offset);
        break;
    case RADIO_ACTION_MAG_LEVEL_CANCEL:
        mag_level_turn_cancel();
        break;
    default:
        return RADIO_CFG_ERR_UNKNOWN_ACTION;
    }
    return 0U; /* PARAM_OK */
}

static uint16_t tenths(float v) {
    long const t = lroundf(v * 10.0f);
    return (uint16_t)(t < 0 ? 0 : (t > 0xFFFF ? 0xFFFF : t));
}

static uint16_t saturate16(uint32_t v) {
    return (uint16_t)(v > 0xFFFFU ? 0xFFFFU : v);
}

bool radio_cfg_action_mag_status(RadioMagStatus *out) {
    static MagSample sample;
    static MagCalProgress cal;
    static MagLevelProgress level;
    memset(out, 0, sizeof(*out));
    mag_get_latest(&sample);
    if (sample.status != SENSOR_STATUS_FAILED) {
        out->flags |= RADIO_MAG_FLAG_FOUND;
        float const *f = sample.field_ut;
        out->field_total_dut = tenths(sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]));
    }
    if (sample.calibrated) {
        out->flags |= RADIO_MAG_FLAG_CALIBRATED;
    }
    if (sample.heading_valid) {
        out->flags |= RADIO_MAG_FLAG_HEADING;
        out->heading_ddeg = (uint16_t)(tenths(sample.heading_deg) % 3600U);
    }

    mag_calibrate_progress(&cal);
    mag_level_turn_progress(&level);
    if (cal.started) {
        out->state = cal.running ? RADIO_MAG_STATE_CALIBRATING : RADIO_MAG_STATE_CALIBRATION_TIMED_OUT;
        out->samples = saturate16(cal.samples);
        out->rejected = saturate16(cal.rejected);
        out->coverage_pct = cal.status.coverage_pct;
        out->cells = cal.status.cells;
        if (cal.status.fitted) {
            out->flags |= RADIO_MAG_FLAG_FITTED;
            out->radius_dut = tenths(cal.status.radius_ut);
            out->residual_dpct = tenths(cal.status.residual_pct);
        }
    } else if (level.started) {
        out->state = level.running ? RADIO_MAG_STATE_LEVEL_TURN : RADIO_MAG_STATE_LEVEL_TURN_TIMED_OUT;
        out->samples = saturate16(level.samples);
        out->coverage_pct = level.status.turned_pct;
        out->cells = level.status.bins;
        out->vertical_dut = tenths(level.status.vertical_spread_ut);
        if (level.status.fitted) {
            out->flags |= RADIO_MAG_FLAG_FITTED;
            out->radius_dut = tenths(level.status.radius_ut);
            out->residual_dpct = tenths(level.status.residual_pct);
        }
    }
    return true;
}

#else /* no compass on this board */

bool radio_cfg_actions_available(void) {
    return false;
}

uint8_t radio_cfg_action_run(uint8_t action, uint8_t *result) {
    (void)action;
    *result = 0U;
    return RADIO_CFG_ERR_UNKNOWN_ACTION;
}

bool radio_cfg_action_mag_status(RadioMagStatus *out) {
    (void)out;
    return false;
}

#endif
#endif /* HELM_FEATURE_RADIO_CFG */
