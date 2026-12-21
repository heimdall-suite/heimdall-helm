/* The compass actions, played out (#180): for tests/test_radio_cfg.c and
   the radio scripts' helm_sim. No compass: each status read moves a
   running calibration or flat turn on by a step, as a user turning the
   module would, so a script's wizard can be walked through on the PC. */
#include "fake_radio_actions.h"

#include "radio_cfg.h"

#include <string.h>

bool fake_actions_available = true;
int fake_actions_runs;
uint8_t fake_actions_last;
/* How far one status read moves coverage on (%), and where it stops. */
uint8_t fake_actions_step_pct = 25U;
uint8_t fake_actions_cal_stops_at = 100U;
uint8_t fake_actions_level_stops_at = 100U;

static uint8_t state;
static bool calibrated;
static uint8_t coverage;
static uint16_t samples;

void fake_actions_reset(void) {
    fake_actions_available = true;
    fake_actions_runs = 0;
    fake_actions_last = 0U;
    fake_actions_step_pct = 25U;
    fake_actions_cal_stops_at = 100U;
    fake_actions_level_stops_at = 100U;
    state = RADIO_MAG_STATE_IDLE;
    calibrated = false;
    coverage = 0U;
    samples = 0U;
}

bool radio_cfg_actions_available(void) {
    return fake_actions_available;
}

uint8_t radio_cfg_action_run(uint8_t action, uint8_t *result) {
    *result = RADIO_ACTION_OK;
    if (!fake_actions_available || action < RADIO_ACTION_MAG_CAL_START || action > RADIO_ACTION_MAG_LEVEL_CANCEL) {
        return RADIO_CFG_ERR_UNKNOWN_ACTION;
    }
    fake_actions_runs++;
    fake_actions_last = action;
    switch (action) {
    case RADIO_ACTION_MAG_CAL_START:
        state = RADIO_MAG_STATE_CALIBRATING;
        coverage = 0U;
        samples = 0U;
        break;
    case RADIO_ACTION_MAG_CAL_FINISH:
        if (state != RADIO_MAG_STATE_CALIBRATING) {
            *result = RADIO_ACTION_TOO_FEW;
        } else if (coverage < 75U) {
            *result = RADIO_ACTION_NOT_TURNED;
        } else {
            calibrated = true;
        }
        state = RADIO_MAG_STATE_IDLE;
        break;
    case RADIO_ACTION_MAG_LEVEL_START:
        if (!calibrated) {
            *result = RADIO_ACTION_NOT_CALIBRATED;
        } else {
            state = RADIO_MAG_STATE_LEVEL_TURN;
            coverage = 0U;
            samples = 0U;
        }
        break;
    case RADIO_ACTION_MAG_LEVEL_FINISH:
        if (state != RADIO_MAG_STATE_LEVEL_TURN) {
            *result = RADIO_ACTION_TOO_FEW;
        } else if (coverage < 100U) {
            *result = RADIO_ACTION_NOT_TURNED;
        }
        state = RADIO_MAG_STATE_IDLE;
        break;
    default: /* the cancels */
        state = RADIO_MAG_STATE_IDLE;
        break;
    }
    return 0U;
}

bool radio_cfg_action_mag_status(RadioMagStatus *out) {
    if (!fake_actions_available) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->state = state;
    out->flags = RADIO_MAG_FLAG_FOUND | (calibrated ? RADIO_MAG_FLAG_CALIBRATED | RADIO_MAG_FLAG_HEADING : 0U);
    out->field_total_dut = 490U;
    out->heading_ddeg = calibrated ? 1234U : 0U;
    uint8_t const stopsAt = state == RADIO_MAG_STATE_CALIBRATING ? fake_actions_cal_stops_at : fake_actions_level_stops_at;
    if (state == RADIO_MAG_STATE_CALIBRATING || state == RADIO_MAG_STATE_LEVEL_TURN) {
        coverage = (uint8_t)(coverage + fake_actions_step_pct > stopsAt ? stopsAt : coverage + fake_actions_step_pct);
        samples = (uint16_t)(samples + 200U);
        out->samples = samples;
        out->coverage_pct = coverage;
        /* The sectors in order, as many as the coverage. */
        unsigned const total = state == RADIO_MAG_STATE_CALIBRATING ? 24U : 12U;
        unsigned const filled = coverage * total / 100U;
        out->cells = filled >= 32U ? 0xFFFFFFFFUL : (1UL << filled) - 1UL;
        if (samples >= 250U) {
            out->flags |= RADIO_MAG_FLAG_FITTED;
            out->radius_dut = 482U;
            out->residual_dpct = 14U;
        }
        out->vertical_dut = state == RADIO_MAG_STATE_LEVEL_TURN ? 6U : 0U;
    }
    return true;
}
