#ifndef FAKE_RADIO_ACTIONS_H
#define FAKE_RADIO_ACTIONS_H

#include "radio_cfg_actions.h"

/* fake_radio_actions.c: the compass actions, played out step by step. */
extern bool fake_actions_available;
extern int fake_actions_runs;  /* actions run, retries not counted */
extern uint8_t fake_actions_last;
extern uint8_t fake_actions_step_pct;
extern uint8_t fake_actions_cal_stops_at;
extern uint8_t fake_actions_level_stops_at;

void fake_actions_reset(void);

#endif /* FAKE_RADIO_ACTIONS_H */
