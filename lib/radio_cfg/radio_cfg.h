#ifndef HELM_RADIO_CFG_H
#define HELM_RADIO_CFG_H

/* Radio config protocol, the core (#76): message layout, chunking,
   request ids, dispatch to lib/params. Knows nothing about CRSF or
   S.Port; .docs/architecture/radio-config.md is the spec.

   A link adapter hands every chunk it receives to
   radio_cfg_handle_chunk(), and pulls reply chunks with
   radio_cfg_take_chunk() when its own link has room for one (a CRSF
   telemetry slot, an S.Port poll). Both are meant to run in the radio
   config task, never in the RX task: a Save blocks for about a second.
   The task and the adapters come with the links. */

#include <stdbool.h>
#include <stdint.h>

#define RADIO_CFG_VERSION 1U

/* A link, as the core sees it. The core keeps the pointer: one static
   instance per link. */
typedef struct {
    char const *name; /* "crsf", "sport" */
    uint8_t max_chunk; /* bytes per chunk, the chunk byte included: 6 on S.Port */
} radio_link_t;

/* Message types. A reply has the request's type with bit 7 set. */
#define RADIO_CFG_INFO 0x01U
#define RADIO_CFG_PARAM_META 0x02U
#define RADIO_CFG_GET_VALUES 0x03U
#define RADIO_CFG_SET_VALUE 0x04U
#define RADIO_CFG_SAVE 0x05U
#define RADIO_CFG_REVERT 0x06U
#define RADIO_CFG_RUN_ACTION 0x11U    /* radio_cfg_actions.h */
#define RADIO_CFG_ACTION_STATUS 0x12U
#define RADIO_CFG_REPLY 0x80U

/* A reply's status byte: a ParamResult (below 0x80), or one of these. */
#define RADIO_CFG_ERR_UNKNOWN_TYPE 0x80U /* a type this firmware doesn't know */
#define RADIO_CFG_ERR_BAD_LENGTH 0x81U   /* body length wrong for the type, or a read too large */
#define RADIO_CFG_ERR_NOT_FROM_RADIO 0x82U /* SetValue on a PARAM_FLAG_NO_RADIO setting */
#define RADIO_CFG_ERR_BAD_VERSION 0x83U  /* request's protocol version isn't RADIO_CFG_VERSION */
#define RADIO_CFG_ERR_TOO_BIG 0x84U      /* the reply wouldn't fit 255 bytes: a firmware bug */
#define RADIO_CFG_ERR_UNKNOWN_ACTION 0x85U /* an action or status group this firmware doesn't have */

/* Info's capability bits: optional messages this firmware answers. */
#define RADIO_CFG_CAP_REBOOT 0x01U     /* not yet */
#define RADIO_CFG_CAP_RUN_ACTION 0x02U /* RunAction and ActionStatus (radio_cfg_actions.h) */

/* GetValues: the most values one reply holds (255 - status, first id,
   count = 251 bytes). */
#define RADIO_CFG_GET_VALUES_MAX 62U

/* Board name and firmware version for Info; kept, not copied. Call
   before the first chunk. */
void radio_cfg_init(char const *boardName, char const *fwVersion);

/* One chunk from `link`, its chunk byte first. A complete request is
   answered at once: the reply waits for radio_cfg_take_chunk(). A chunk
   out of sequence drops the request it belongs to. */
void radio_cfg_handle_chunk(radio_link_t const *link, uint8_t const *data, uint8_t len);

/* The next chunk of the reply for `link` into `out` (link->max_chunk
   bytes of room). Returns its length, or 0 when there is nothing for
   this link. Safe from another task than radio_cfg_handle_chunk(). */
uint8_t radio_cfg_take_chunk(radio_link_t const *link, uint8_t *out);

/* ---- The radio config task (radio_cfg_task.c): firmware only ---- */

/* The links, one instance each. A link's adapter passes its own. */
extern radio_link_t const radio_cfg_link_crsf;  /* 58: a CRSF frame less the two addresses */
extern radio_link_t const radio_cfg_link_sport; /* 6: one S.Port frame's data */

/* The longest chunk the task's queue keeps. A request is at most 10
   bytes; a longer chunk is cut here, and the core answers "bad length"
   from the header in its first bytes. */
#define RADIO_CFG_QUEUE_CHUNK_MAX 16U

/* Starts the task that runs the core. Board name and firmware version
   for Info. Before the links start. */
void radio_cfg_start(char const *boardName, char const *fwVersion);

/* What a link adapter calls for every chunk it receives, from its own
   task: copies it into the queue and returns at once. False when the
   queue is full or the task isn't running: the chunk is dropped and the
   radio retries. */
bool radio_cfg_queue_chunk(radio_link_t const *link, uint8_t const *data, uint8_t len);

#endif /* HELM_RADIO_CFG_H */
