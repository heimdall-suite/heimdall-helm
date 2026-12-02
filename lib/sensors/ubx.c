#include "ubx.h"

#include <string.h>

/* Fletcher-8 over class, id, length and payload (u-blox's "UBX checksum"). */
static void checksum(uint8_t const *data, uint16_t len, uint8_t *a, uint8_t *b) {
    for (uint16_t i = 0; i < len; i++) {
        *a = (uint8_t)(*a + data[i]);
        *b = (uint8_t)(*b + *a);
    }
}

uint16_t ubx_frame(uint8_t cls, uint8_t id, uint8_t const *payload, uint16_t len, uint8_t *out, uint16_t outSize) {
    if ((uint32_t)len + UBX_OVERHEAD > outSize) {
        return 0U;
    }
    out[0] = UBX_SYNC1;
    out[1] = UBX_SYNC2;
    out[2] = cls;
    out[3] = id;
    out[4] = (uint8_t)(len & 0xFFU);
    out[5] = (uint8_t)(len >> 8);
    if (len > 0U) {
        memcpy(&out[6], payload, len);
    }
    uint8_t a = 0U;
    uint8_t b = 0U;
    checksum(&out[2], (uint16_t)(len + 4U), &a, &b);
    out[6 + len] = a;
    out[7 + len] = b;
    return (uint16_t)(len + UBX_OVERHEAD);
}

/* Bytes of a key's value, from bits 30-28: 1 bit (stored as a byte), 1, 2,
   4 or 8 bytes. 0 for an unknown size. */
static uint8_t key_value_size(uint32_t key) {
    switch ((key >> 28) & 0x7U) {
    case 1:
    case 2:
        return 1U;
    case 3:
        return 2U;
    case 4:
        return 4U;
    default:
        return 0U; /* 8-byte values aren't needed */
    }
}

uint16_t ubx_valset(uint8_t layers, UbxKeyValue const *kv, uint8_t count, uint8_t *out, uint16_t outSize) {
    /* Built here, then framed: room for 16 keys of up to 4 bytes. */
    uint8_t payload[4 + 16 * 8];
    uint16_t len = 0U;
    payload[len++] = 0U; /* version */
    payload[len++] = layers;
    payload[len++] = 0U; /* reserved */
    payload[len++] = 0U;
    for (uint8_t i = 0; i < count; i++) {
        uint8_t const size = key_value_size(kv[i].key);
        if (size == 0U || len + 4U + size > sizeof(payload)) {
            return 0U;
        }
        for (uint8_t k = 0; k < 4U; k++) {
            payload[len++] = (uint8_t)(kv[i].key >> (8U * k));
        }
        for (uint8_t k = 0; k < size; k++) {
            payload[len++] = (uint8_t)(kv[i].value >> (8U * k));
        }
    }
    return ubx_frame(UBX_CLASS_CFG, UBX_ID_CFG_VALSET, payload, len, out, outSize);
}

enum {
    UBX_IDLE = 0,
    UBX_SYNC,     /* had B5 */
    UBX_CLS,
    UBX_ID,
    UBX_LEN1,
    UBX_LEN2,
    UBX_PAYLOAD,
    UBX_CK_A,
    UBX_CK_B,
};

void ubx_parser_reset(UbxParser *p) {
    p->state = UBX_IDLE;
}

bool ubx_parser_busy(UbxParser const *p) {
    return p->state != UBX_IDLE;
}

static void add(UbxParser *p, uint8_t b) {
    p->ckA = (uint8_t)(p->ckA + b);
    p->ckB = (uint8_t)(p->ckB + p->ckA);
}

bool ubx_parser_feed(UbxParser *p, uint8_t b) {
    switch (p->state) {
    case UBX_IDLE:
        if (b == UBX_SYNC1) {
            p->state = UBX_SYNC;
        }
        return false;
    case UBX_SYNC:
        p->state = b == UBX_SYNC2 ? UBX_CLS : UBX_IDLE;
        p->ckA = 0U;
        p->ckB = 0U;
        return false;
    case UBX_CLS:
        p->cls = b;
        add(p, b);
        p->state = UBX_ID;
        return false;
    case UBX_ID:
        p->id = b;
        add(p, b);
        p->state = UBX_LEN1;
        return false;
    case UBX_LEN1:
        p->len = b;
        add(p, b);
        p->state = UBX_LEN2;
        return false;
    case UBX_LEN2:
        p->len = (uint16_t)(p->len | ((uint16_t)b << 8));
        add(p, b);
        p->pos = 0U;
        p->state = p->len > 0U ? UBX_PAYLOAD : UBX_CK_A;
        return false;
    case UBX_PAYLOAD:
        if (p->pos < UBX_MAX_PAYLOAD) {
            p->payload[p->pos] = b;
        }
        p->pos++;
        add(p, b);
        if (p->pos == p->len) {
            p->state = UBX_CK_A;
        }
        return false;
    case UBX_CK_A:
        p->state = b == p->ckA ? UBX_CK_B : UBX_IDLE;
        return false;
    case UBX_CK_B:
        p->state = UBX_IDLE;
        return b == p->ckB && p->len <= UBX_MAX_PAYLOAD;
    default:
        p->state = UBX_IDLE;
        return false;
    }
}
