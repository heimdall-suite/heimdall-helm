#include "fake_radio_cfg.h"

#include <string.h>

radio_link_t const radio_cfg_link_crsf = {"crsf", 58U};
radio_link_t const radio_cfg_link_sport = {"sport", 6U};

radio_link_t const *fake_cfg_queued_link;
uint8_t fake_cfg_queued[64];
uint8_t fake_cfg_queued_len;
int fake_cfg_queued_count;

static radio_link_t const *stagedLink;
static uint8_t staged[64];
static uint8_t stagedLen;

bool radio_cfg_queue_chunk(radio_link_t const *link, uint8_t const *data, uint8_t len) {
    fake_cfg_queued_link = link;
    fake_cfg_queued_len = len;
    memcpy(fake_cfg_queued, data, len);
    fake_cfg_queued_count++;
    return true;
}

void fake_cfg_stage_reply(radio_link_t const *link, uint8_t const *chunk, uint8_t len) {
    stagedLink = link;
    stagedLen = len;
    memcpy(staged, chunk, len);
}

uint8_t radio_cfg_take_chunk(radio_link_t const *link, uint8_t *out) {
    if (link != stagedLink || stagedLen == 0U) {
        return 0U;
    }
    uint8_t const n = stagedLen;
    memcpy(out, staged, n);
    stagedLen = 0U;
    return n;
}
