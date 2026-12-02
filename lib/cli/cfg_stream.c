#include "cfg_stream.h"

#include <stdlib.h>
#include <string.h>

char const *const g_cfgGroupNames[CFG_GROUP_COUNT] = {"rc", "out", "telem"};

void cfg_stream_reset(CfgStream *s) {
    memset(s, 0, sizeof(*s));
}

void cfg_stream_touch(CfgStream *s, uint32_t nowMs) {
    s->lastCommandMs = nowMs;
    s->active = true;
}

bool cfg_stream_expired(CfgStream *s, uint32_t nowMs) {
    if (!s->active || (uint32_t)(nowMs - s->lastCommandMs) <= CFG_KEEPALIVE_MS) {
        return false;
    }
    cfg_stream_reset(s);
    return true;
}

static int find_group(char const *name, size_t len) {
    for (int g = 0; g < CFG_GROUP_COUNT; g++) {
        if (strlen(g_cfgGroupNames[g]) == len && strncmp(g_cfgGroupNames[g], name, len) == 0) {
            return g;
        }
    }
    return -1;
}

CfgStreamResult cfg_stream_apply(CfgStream *s, char const *args, uint32_t nowMs, char *badGroup, size_t badLen) {
    if (strcmp(args, "off") == 0) {
        for (int g = 0; g < CFG_GROUP_COUNT; g++) {
            s->hz[g] = 0;
        }
        return CFG_STREAM_OK;
    }

    char const *space = strchr(args, ' ');
    if (space == NULL || space == args) {
        return CFG_STREAM_ERR_FORMAT;
    }
    char *end = NULL;
    char const *rateStr = space + 1;
    unsigned long const rate = strtoul(rateStr, &end, 10);
    if (end == rateStr || *end != '\0' || rateStr[0] == '-') {
        return CFG_STREAM_ERR_FORMAT;
    }
    uint8_t const hz = rate == 0UL ? 0U : (rate > CFG_STREAM_MAX_HZ ? (uint8_t)CFG_STREAM_MAX_HZ : (uint8_t)rate);

    /* Check every name before changing anything. */
    bool chosen[CFG_GROUP_COUNT] = {false};
    char const *p = args;
    while (p < space) {
        char const *comma = memchr(p, ',', (size_t)(space - p));
        char const *stop = comma != NULL ? comma : space;
        int const g = find_group(p, (size_t)(stop - p));
        if (g < 0) {
            size_t const n = (size_t)(stop - p) < badLen - 1U ? (size_t)(stop - p) : badLen - 1U;
            memcpy(badGroup, p, n);
            badGroup[n] = '\0';
            return CFG_STREAM_ERR_GROUP;
        }
        chosen[g] = true;
        p = stop + 1;
    }

    for (int g = 0; g < CFG_GROUP_COUNT; g++) {
        if (chosen[g]) {
            s->hz[g] = hz;
            s->due[g] = nowMs; /* first line at once */
        }
    }
    return CFG_STREAM_OK;
}

bool cfg_stream_due(CfgStream *s, CfgGroup g, uint32_t nowMs) {
    if (s->hz[g] == 0U || (int32_t)(nowMs - s->due[g]) < 0) {
        return false;
    }
    uint32_t const period = 1000U / s->hz[g];
    s->due[g] += period;
    if ((int32_t)(nowMs - s->due[g]) >= 0) {
        s->due[g] = nowMs + period; /* fell behind: skip, don't burst */
    }
    return true;
}
