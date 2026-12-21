#include "radio_cfg.h"

#include "params.h"
#include "radio_cfg_actions.h"

#include "FreeRTOS.h"
#include "task.h"

#include <string.h>

/* Message header (spec: Message format). */
#define HEADER_LEN 4U
#define H_VERSION 0U
#define H_TYPE 1U
#define H_ID 2U
#define H_BODY_LEN 3U

/* Chunk byte: bit 7 first chunk, bits 3-0 sequence. */
#define CHUNK_FIRST 0x80U
#define CHUNK_SEQ_MASK 0x0FU

/* The longest request body: SetValue's id (2) and value (4). A request
   only ever carries that much, so the buffer is small; a longer one is
   answered "bad length" as soon as its header is in. */
#define REQUEST_MAX_BODY 6U
#define REQUEST_MAX (HEADER_LEN + REQUEST_MAX_BODY)
#define REPLY_MAX_BODY 255U

static char const *s_board = "";
static char const *s_fw = "";

/* The request being put together, from one link at a time: a first chunk
   from any link starts over. */
static radio_link_t const *s_rxLink;
static uint8_t s_request[REQUEST_MAX];
static uint8_t s_requestLen;
static uint8_t s_requestSeq; /* the sequence number the next chunk must have */
static bool s_assembling;

/* The last request answered, byte for byte, and its reply. A retry is
   the same request again (spec: a retry never does the work twice): it
   gets this reply resent, and Save doesn't run twice. */
static uint8_t s_lastRequest[REQUEST_MAX];
static uint8_t s_lastRequestLen;

/* The reply. s_replyLen 0 while there is none, or while one is being
   built; radio_cfg_take_chunk() reads it under a critical section. */
static radio_link_t const *s_txLink;
static uint8_t s_reply[HEADER_LEN + REPLY_MAX_BODY];
static uint16_t s_replyLen;
static uint16_t s_replySent;
static uint8_t s_replySeq;

void radio_cfg_init(char const *boardName, char const *fwVersion) {
    s_board = boardName;
    s_fw = fwVersion;
}

/* ---- Building a reply ---- */

/* The reply being built: s_reply's body from s_reply[HEADER_LEN]. */
static uint16_t s_bodyLen;
static bool s_overflow;

static void put_u8(uint8_t v) {
    if (s_bodyLen >= REPLY_MAX_BODY) {
        s_overflow = true;
        return;
    }
    s_reply[HEADER_LEN + s_bodyLen++] = v;
}

/* Little-endian, as the whole protocol. */
static void put_u16(uint16_t v) {
    put_u8((uint8_t)(v & 0xFFU));
    put_u8((uint8_t)(v >> 8));
}

static void put_u32(uint32_t v) {
    put_u16((uint16_t)(v & 0xFFFFU));
    put_u16((uint16_t)(v >> 16));
}

/* str: one length byte, then that many bytes, no terminator. */
static void put_str(char const *s) {
    size_t const len = (s != NULL) ? strlen(s) : 0U;
    if (len > 255U) {
        s_overflow = true;
        return;
    }
    put_u8((uint8_t)len);
    for (size_t i = 0; i < len; i++) {
        put_u8((uint8_t)s[i]);
    }
}

/* Starts a reply to the request in s_request: hides any earlier reply
   from radio_cfg_take_chunk() until reply_publish(). */
static void reply_begin(uint8_t status) {
    taskENTER_CRITICAL();
    s_replyLen = 0U;
    taskEXIT_CRITICAL();
    s_bodyLen = 0U;
    s_overflow = false;
    put_u8(status);
}

static void reply_publish(radio_link_t const *link) {
    if (s_overflow) {
        s_bodyLen = 0U;
        s_overflow = false;
        put_u8(RADIO_CFG_ERR_TOO_BIG);
    }
    s_reply[H_VERSION] = RADIO_CFG_VERSION;
    s_reply[H_TYPE] = (uint8_t)(s_request[H_TYPE] | RADIO_CFG_REPLY);
    s_reply[H_ID] = s_request[H_ID];
    s_reply[H_BODY_LEN] = (uint8_t)s_bodyLen;
    taskENTER_CRITICAL();
    s_txLink = link;
    s_replySent = 0U;
    s_replySeq = 0U;
    s_replyLen = (uint16_t)(HEADER_LEN + s_bodyLen);
    taskEXIT_CRITICAL();
}

static void reply_status(radio_link_t const *link, uint8_t status) {
    reply_begin(status);
    reply_publish(link);
}

/* ---- Reading a request ---- */

static uint8_t const *body(void) {
    return &s_request[HEADER_LEN];
}

static uint16_t get_u16(uint8_t const *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_u32(uint8_t const *p) {
    return (uint32_t)get_u16(p) | ((uint32_t)get_u16(p + 2) << 16);
}

/* Bit i set when port letter i (A = 0) exists for `transport`. */
static uint16_t port_mask(ParamPortTransport transport) {
    uint16_t mask = 0U;
    for (uint8_t i = 0; i < HELM_PORT_LETTER_COUNT; i++) {
        if (param_port_exists(i, transport)) {
            mask |= (uint16_t)(1U << i);
        }
    }
    return mask;
}

/* ---- The messages (spec: the table under Message format) ---- */

static void do_info(radio_link_t const *link) {
    reply_begin(PARAM_OK);
    put_u8(RADIO_CFG_VERSION);
    put_u8(radio_cfg_actions_available() ? RADIO_CFG_CAP_RUN_ACTION : 0U);
    put_u8(param_unsaved() ? 0x01U : 0x00U);
    put_u16((uint16_t)PARAM_COUNT);
    put_u8(REPLY_MAX_BODY);
    put_u16(port_mask(PARAM_PORT_TRANSPORT_UART));
    put_u16(port_mask(PARAM_PORT_TRANSPORT_I2C));
    put_str(s_board);
    put_str(s_fw);
    reply_publish(link);
}

static void do_param_meta(radio_link_t const *link) {
    uint16_t const id = get_u16(body());
    if (id >= PARAM_COUNT) {
        reply_status(link, PARAM_ERR_UNKNOWN_PARAM);
        return;
    }
    ParamDef const *def = &g_paramDefs[id];
    bool const isPort = def->kind == PARAM_KIND_PORT;
    reply_begin(PARAM_OK);
    put_u16(id);
    put_u8(def->type == PARAM_TYPE_I32 ? 1U : 0U);
    put_u8(def->kind);
    put_u8(def->unit);
    put_u8(def->flags);
    /* A port has no min/max: min says which of Info's port masks applies. */
    put_u32(isPort ? (uint32_t)param_port_transport((ParamId)id) : def->min);
    put_u32(isPort ? 0U : def->max);
    put_u32(def->defaultValue);
    put_str(def->name);
    put_str(def->choices);
    reply_publish(link);
}

static void do_get_values(radio_link_t const *link) {
    uint16_t const first = get_u16(body());
    uint8_t const count = body()[2];
    if (count > RADIO_CFG_GET_VALUES_MAX || (uint32_t)first + count > PARAM_COUNT) {
        reply_status(link, RADIO_CFG_ERR_BAD_LENGTH);
        return;
    }
    reply_begin(PARAM_OK);
    put_u16(first);
    put_u8(count);
    for (uint8_t i = 0; i < count; i++) {
        uint32_t value = 0U;
        param_get_u32((ParamId)(first + i), &value);
        put_u32(value);
    }
    reply_publish(link);
}

static void do_run_action(radio_link_t const *link) {
    uint8_t result = 0U;
    uint8_t const status = radio_cfg_action_run(body()[0], &result);
    reply_begin(status);
    if (status == PARAM_OK) {
        put_u8(result);
    }
    reply_publish(link);
}

static void do_action_status(radio_link_t const *link) {
    uint8_t const group = body()[0];
    RadioMagStatus mag;
    if (group != RADIO_ACTION_GROUP_MAG || !radio_cfg_action_mag_status(&mag)) {
        reply_status(link, RADIO_CFG_ERR_UNKNOWN_ACTION);
        return;
    }
    reply_begin(PARAM_OK);
    put_u8(group);
    put_u8(mag.state);
    put_u8(mag.flags);
    put_u16(mag.field_total_dut);
    put_u16(mag.heading_ddeg);
    put_u16(mag.samples);
    put_u16(mag.rejected);
    put_u8(mag.coverage_pct);
    put_u32(mag.cells);
    put_u16(mag.radius_dut);
    put_u16(mag.residual_dpct);
    put_u16(mag.vertical_dut);
    reply_publish(link);
}

/* Through the same checked setters as `param set` and `cfg set`. */
static uint8_t set_value(uint16_t id, uint32_t value) {
    if (id >= PARAM_COUNT) {
        return PARAM_ERR_UNKNOWN_PARAM;
    }
    if (g_paramDefs[id].flags & PARAM_FLAG_NO_RADIO) {
        return RADIO_CFG_ERR_NOT_FROM_RADIO;
    }
    if (param_id_is_port_field((ParamId)id)) {
        if (value > PARAM_PORT_UNSET) {
            return PARAM_ERR_PORT_MISSING;
        }
        return param_set_port((ParamId)id, (uint8_t)value, param_port_transport((ParamId)id));
    }
    return param_set_checked((ParamId)id, value);
}

/* Expected body length per request type; -1 for an unknown type. */
static int body_len_for(uint8_t type) {
    switch (type) {
    case RADIO_CFG_INFO:
    case RADIO_CFG_SAVE:
    case RADIO_CFG_REVERT:
        return 0;
    case RADIO_CFG_PARAM_META:
        return 2;
    case RADIO_CFG_RUN_ACTION:
    case RADIO_CFG_ACTION_STATUS:
        return 1;
    case RADIO_CFG_GET_VALUES:
        return 3;
    case RADIO_CFG_SET_VALUE:
        return 6;
    default:
        return -1;
    }
}

static void handle_request(radio_link_t const *link) {
    /* A retry: the same request again, from the same link. Resend the
       reply from its start, and do nothing else. */
    if (s_requestLen == s_lastRequestLen && link == s_txLink && s_replyLen != 0U &&
        memcmp(s_request, s_lastRequest, s_requestLen) == 0) {
        taskENTER_CRITICAL();
        s_replySent = 0U;
        s_replySeq = 0U;
        taskEXIT_CRITICAL();
        return;
    }
    memcpy(s_lastRequest, s_request, s_requestLen);
    s_lastRequestLen = s_requestLen;

    if (s_request[H_VERSION] != RADIO_CFG_VERSION) {
        reply_status(link, RADIO_CFG_ERR_BAD_VERSION);
        return;
    }
    uint8_t const type = s_request[H_TYPE];
    int const want = body_len_for(type);
    if (want < 0) {
        reply_status(link, RADIO_CFG_ERR_UNKNOWN_TYPE);
        return;
    }
    if (s_request[H_BODY_LEN] != (uint8_t)want) {
        reply_status(link, RADIO_CFG_ERR_BAD_LENGTH);
        return;
    }

    switch (type) {
    case RADIO_CFG_INFO:
        do_info(link);
        break;
    case RADIO_CFG_PARAM_META:
        do_param_meta(link);
        break;
    case RADIO_CFG_GET_VALUES:
        do_get_values(link);
        break;
    case RADIO_CFG_SET_VALUE:
        reply_status(link, set_value(get_u16(body()), get_u32(body() + 2)));
        break;
    case RADIO_CFG_SAVE:
        reply_status(link, (uint8_t)param_save());
        break;
    case RADIO_CFG_REVERT:
        reply_status(link, (uint8_t)param_revert());
        break;
    case RADIO_CFG_RUN_ACTION:
        do_run_action(link);
        break;
    case RADIO_CFG_ACTION_STATUS:
        do_action_status(link);
        break;
    default:
        break; /* body_len_for() already refused it */
    }
}

/* ---- Chunks ---- */

void radio_cfg_handle_chunk(radio_link_t const *link, uint8_t const *data, uint8_t len) {
    if (link == NULL || data == NULL || len < 1U) {
        return;
    }
    uint8_t const seq = data[0] & CHUNK_SEQ_MASK;
    if (data[0] & CHUNK_FIRST) {
        s_rxLink = link;
        s_requestLen = 0U;
        s_assembling = true;
    } else if (!s_assembling || link != s_rxLink || seq != s_requestSeq) {
        s_assembling = false; /* a gap, or no start: drop the message */
        return;
    }
    s_requestSeq = (uint8_t)((seq + 1U) & CHUNK_SEQ_MASK);

    for (uint8_t i = 1U; i < len && s_assembling; i++) {
        s_request[s_requestLen++] = data[i];
        if (s_requestLen == HEADER_LEN && s_request[H_BODY_LEN] > REQUEST_MAX_BODY) {
            /* Longer than any request: answer now, ignore the rest. */
            s_assembling = false;
            handle_request(link);
            return;
        }
        if (s_requestLen >= HEADER_LEN && s_requestLen == HEADER_LEN + s_request[H_BODY_LEN]) {
            /* Complete. Bytes after it in this chunk are padding (an S.Port
               frame is always 6 bytes). */
            s_assembling = false;
            handle_request(link);
            return;
        }
    }
}

uint8_t radio_cfg_take_chunk(radio_link_t const *link, uint8_t *out) {
    uint8_t n = 0U;
    taskENTER_CRITICAL();
    if (link != NULL && link == s_txLink && link->max_chunk > 1U && s_replySent < s_replyLen) {
        out[0] = (uint8_t)((s_replySent == 0U ? CHUNK_FIRST : 0U) | (s_replySeq & CHUNK_SEQ_MASK));
        uint16_t const left = (uint16_t)(s_replyLen - s_replySent);
        uint16_t const room = (uint16_t)(link->max_chunk - 1U);
        uint16_t const take = left < room ? left : room;
        memcpy(&out[1], &s_reply[s_replySent], take);
        s_replySent = (uint16_t)(s_replySent + take);
        s_replySeq = (uint8_t)((s_replySeq + 1U) & CHUNK_SEQ_MASK);
        n = (uint8_t)(take + 1U);
    }
    taskEXIT_CRITICAL();
    return n;
}
