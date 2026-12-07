#ifndef HELM_TEST_FAKE_RADIO_CFG_H
#define HELM_TEST_FAKE_RADIO_CFG_H

/* PC tests: the radio config task as a link adapter sees it (#76). The
   tests of the links check what they queue and what they send; the core
   has its own test (test_radio_cfg.c). */
#include "radio_cfg.h"

/* The last chunk a link queued, and how many it queued. */
extern radio_link_t const *fake_cfg_queued_link;
extern uint8_t fake_cfg_queued[64];
extern uint8_t fake_cfg_queued_len;
extern int fake_cfg_queued_count;

/* The reply chunk radio_cfg_take_chunk() hands out once, to `link`. */
void fake_cfg_stage_reply(radio_link_t const *link, uint8_t const *chunk, uint8_t len);

#endif
