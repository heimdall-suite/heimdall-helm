#ifndef HELM_RADIO_CFG_ACTIONS_H
#define HELM_RADIO_CFG_ACTIONS_H

/* What a radio can run (#180): RunAction and ActionStatus, the protocol's
   optional pair (.docs/architecture/radio-config.md). The core passes
   them here and knows nothing of what they do; the firmware's are in
   radio_cfg_actions.c, the PC tests bring their own. */

#include <stdbool.h>
#include <stdint.h>

/* Actions. Only the compass so far: its calibration (#177), then the
   flat turn that corrects what's left of the horizontal centre. */
#define RADIO_ACTION_MAG_CAL_START 0x01U
#define RADIO_ACTION_MAG_CAL_FINISH 0x02U
#define RADIO_ACTION_MAG_CAL_CANCEL 0x03U
#define RADIO_ACTION_MAG_LEVEL_START 0x04U
#define RADIO_ACTION_MAG_LEVEL_FINISH 0x05U
#define RADIO_ACTION_MAG_LEVEL_CANCEL 0x06U

/* RunAction's result byte: the compass's own (MagCalResult's numbers),
   and one more. */
#define RADIO_ACTION_OK 0U
#define RADIO_ACTION_TOO_FEW 1U
#define RADIO_ACTION_NOT_TURNED 2U
#define RADIO_ACTION_FIELD_RANGE 3U
#define RADIO_ACTION_POOR_FIT 4U
#define RADIO_ACTION_BUSY 5U
#define RADIO_ACTION_NOT_CALIBRATED 6U /* the flat turn needs a calibration first */

/* ActionStatus groups. */
#define RADIO_ACTION_GROUP_MAG 0x01U

/* The compass group's state byte. */
#define RADIO_MAG_STATE_IDLE 0U
#define RADIO_MAG_STATE_CALIBRATING 1U
#define RADIO_MAG_STATE_CALIBRATION_TIMED_OUT 2U /* collected, waiting for finish */
#define RADIO_MAG_STATE_LEVEL_TURN 3U
#define RADIO_MAG_STATE_LEVEL_TURN_TIMED_OUT 4U

/* The compass group's flags byte. */
#define RADIO_MAG_FLAG_FOUND 0x01U      /* a fresh field (OK or STALE) */
#define RADIO_MAG_FLAG_CALIBRATED 0x02U
#define RADIO_MAG_FLAG_HEADING 0x04U    /* heading valid */
#define RADIO_MAG_FLAG_FITTED 0x08U     /* the running calibration or flat turn has a fit */

/* The compass group's record, after the group byte; little-endian, as
   the protocol. Tenths: uT, degrees, %. */
typedef struct {
    uint8_t state;
    uint8_t flags;
    uint16_t field_total_dut; /* the raw field's total */
    uint16_t heading_ddeg;    /* 0-3599 */
    uint16_t samples;         /* counted, saturating */
    uint16_t rejected;
    uint8_t coverage_pct;     /* calibration: sectors; flat turn: how much of the turn */
    uint32_t cells;           /* calibration: 24 sector bits; flat turn: 12 */
    uint16_t radius_dut;
    uint16_t residual_dpct;
    uint16_t vertical_dut;    /* flat turn: the vertical part's spread */
} RadioMagStatus;
#define RADIO_MAG_STATUS_LEN 21U

/* True when the firmware has any action: Info's RunAction bit. */
bool radio_cfg_actions_available(void);

/* Runs one. Returns the reply's status: PARAM_OK (0) and *result, or
   RADIO_CFG_ERR_UNKNOWN_ACTION. */
uint8_t radio_cfg_action_run(uint8_t action, uint8_t *result);

/* The compass group's record; false when the firmware has no compass. */
bool radio_cfg_action_mag_status(RadioMagStatus *mag);

#endif /* HELM_RADIO_CFG_ACTIONS_H */
