#ifndef HELM_CFG_STREAM_H
#define HELM_CFG_STREAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* `cfg stream` bookkeeping (#71): which groups a client gets, how often,
   when each is next due, and the keepalive. No I/O and no RTOS, so the PC
   tests cover it (tests/test_cfg_stream.c); cfg_live.c does the printing.

   A client session starts with any `cfg` command and lapses
   CFG_KEEPALIVE_MS after the last one: then every rate drops to 0, so a
   closed tab or a pulled cable can't leave the board streaming. Clients
   send `cfg ping` to stay in. */

typedef enum {
    CFG_GROUP_RC,    /* receiver channels and link state */
    CFG_GROUP_OUT,   /* the pulse per output */
    CFG_GROUP_TELEM, /* the `cfg fields` values */
    CFG_GROUP_COUNT,
} CfgGroup;

#define CFG_STREAM_MAX_HZ 25U
#define CFG_KEEPALIVE_MS 2000U

extern char const *const g_cfgGroupNames[CFG_GROUP_COUNT];

typedef struct {
    uint8_t hz[CFG_GROUP_COUNT];   /* 0 = off */
    uint32_t due[CFG_GROUP_COUNT]; /* tick of the next line */
    uint32_t lastCommandMs;
    bool active; /* a client sent a cfg command within CFG_KEEPALIVE_MS */
} CfgStream;

typedef enum {
    CFG_STREAM_OK,
    CFG_STREAM_ERR_GROUP,  /* a name that isn't a group */
    CFG_STREAM_ERR_FORMAT, /* not "off" or "<group>[,<group>...] <hz>" */
} CfgStreamResult;

void cfg_stream_reset(CfgStream *s);

/* Any cfg command: starts or extends the session. */
void cfg_stream_touch(CfgStream *s, uint32_t nowMs);

/* True once, when the session lapses; every rate is then 0. */
bool cfg_stream_expired(CfgStream *s, uint32_t nowMs);

/* `cfg stream`'s arguments: "off", or groups and a rate ("rc,out 20").
   The rate is clamped to 1..CFG_STREAM_MAX_HZ; 0 stops those groups;
   groups not named keep theirs. All or nothing: on an error nothing
   changes, and an unknown name is copied to badGroup. */
CfgStreamResult cfg_stream_apply(CfgStream *s, char const *args, uint32_t nowMs, char *badGroup, size_t badLen);

/* Whether group g has a line due now; if so, schedules the next one. A
   late caller gets one line, not a burst to catch up. */
bool cfg_stream_due(CfgStream *s, CfgGroup g, uint32_t nowMs);

#endif /* HELM_CFG_STREAM_H */
