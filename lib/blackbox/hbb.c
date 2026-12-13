/* The Helm blackbox log format (#43): see hbb.h. */
#include "hbb.h"

#include <string.h>

/* ---- Writing ---- */

void hbb_writer_init(HbbWriter *w, uint8_t *buf, size_t cap) {
    w->buf = buf;
    w->cap = cap;
    w->len = 0U;
    w->overflow = false;
}

static void put_bytes(HbbWriter *w, void const *src, size_t n) {
    if (w->overflow || w->cap - w->len < n) {
        w->overflow = true;
        return;
    }
    memcpy(&w->buf[w->len], src, n);
    w->len += n;
}

static void put_u8(HbbWriter *w, uint8_t v) {
    put_bytes(w, &v, 1U);
}

static void put_u16(HbbWriter *w, uint16_t v) {
    uint8_t const b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    put_bytes(w, b, 2U);
}

static void put_u32(HbbWriter *w, uint32_t v) {
    uint8_t const b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    put_bytes(w, b, 4U);
}

static void put_f32(HbbWriter *w, float v) {
    uint32_t u;
    memcpy(&u, &v, 4U);
    put_u32(w, u);
}

static void put_string(HbbWriter *w, char const *s, size_t field) {
    uint8_t b[64] = {0};
    size_t const n = strnlen(s, field - 1U);
    memcpy(b, s, n);
    put_bytes(w, b, field);
}

/* Scaled to an int16, clamped. */
static int16_t scaled(float v, float scale) {
    float const x = v * scale;
    if (x > 32767.0f) {
        return 32767;
    }
    if (x < -32767.0f) {
        return -32767;
    }
    return (int16_t)(x < 0.0f ? x - 0.5f : x + 0.5f);
}

/* A record: begin() leaves room for type and length, end() fills them in,
   or takes the record back if anything didn't fit. */
static size_t begin(HbbWriter *w, uint8_t type) {
    size_t const start = w->len;
    put_u8(w, type);
    put_u16(w, 0U);
    return start;
}

static bool end(HbbWriter *w, size_t start, bool wasOverflow) {
    size_t const len = w->len - start - HBB_RECORD_HEADER_BYTES;
    if (w->overflow || len > 0xFFFFU) {
        w->len = start;
        w->overflow = wasOverflow;
        return false;
    }
    w->buf[start + 1U] = (uint8_t)len;
    w->buf[start + 2U] = (uint8_t)(len >> 8);
    return true;
}

bool hbb_put_header(HbbWriter *w, HbbHeader const *h) {
    bool const was = w->overflow;
    size_t const start = begin(w, HBB_HEADER);
    put_bytes(w, HBB_MAGIC, sizeof(HBB_MAGIC));
    put_u16(w, HBB_VERSION);
    put_string(w, h->board, sizeof(h->board));
    put_string(w, h->firmware, sizeof(h->firmware));
    put_u32(w, h->startMs);
    put_u32(w, h->imuRateHz);
    put_u32(w, h->imuMeasuredMilliHz);
    put_u32(w, h->framePeriodUs);
    put_f32(w, h->accelGPerLsb);
    put_f32(w, h->gyroDpsPerLsb);
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            put_f32(w, h->chipToBoard[r][c]);
        }
    }
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            put_f32(w, h->rotation[r][c]);
        }
    }
    put_u8(w, h->calibrated ? 1U : 0U);
    for (int i = 0; i < 3; i++) {
        put_f32(w, h->gyroBiasDps[i]);
    }
    return end(w, start, was);
}

static size_t paramsStart;
static bool paramsWas;

void hbb_params_begin(HbbWriter *w, uint16_t count) {
    paramsWas = w->overflow;
    paramsStart = begin(w, HBB_PARAMS);
    put_u16(w, count);
}

void hbb_params_add(HbbWriter *w, char const *name, uint32_t value) {
    size_t const n = strnlen(name, 255U);
    put_u8(w, (uint8_t)n);
    put_bytes(w, name, n);
    put_u32(w, value);
}

bool hbb_params_end(HbbWriter *w) {
    return end(w, paramsStart, paramsWas);
}

size_t hbb_imu_record_bytes(uint16_t count) {
    return HBB_RECORD_HEADER_BYTES + 12U + (size_t)count * 12U;
}

bool hbb_put_imu(HbbWriter *w, uint32_t first, uint32_t tickMs, bool overflowed, int16_t const (*samples)[6],
                 uint16_t count) {
    bool const was = w->overflow;
    size_t const start = begin(w, HBB_IMU);
    put_u32(w, first);
    put_u32(w, tickMs);
    put_u8(w, overflowed ? 1U : 0U);
    put_u8(w, 0U);
    put_u16(w, count);
    for (uint16_t i = 0; i < count; i++) {
        for (int k = 0; k < 6; k++) {
            put_u16(w, (uint16_t)samples[i][k]);
        }
    }
    return end(w, start, was);
}

bool hbb_put_state(HbbWriter *w, HbbState const *s) {
    bool const was = w->overflow;
    size_t const start = begin(w, HBB_STATE);
    put_u32(w, s->tickMs);
    put_u16(w, (uint16_t)scaled(s->pitchDeg, 100.0f));
    put_u16(w, (uint16_t)scaled(s->rollDeg, 100.0f));
    put_u16(w, (uint16_t)scaled(s->pitchRateDps, 10.0f));
    put_u16(w, (uint16_t)scaled(s->rollRateDps, 10.0f));
    put_u8(w, s->attitudeStatus);
    float const t = s->trust < 0.0f ? 0.0f : (s->trust > 1.0f ? 1.0f : s->trust);
    put_u8(w, (uint8_t)(t * 255.0f + 0.5f));
    put_u8(w, s->rxStatus);
    put_u8(w, s->pitchMode);
    put_u16(w, s->pitchTarget);
    uint8_t const nc = s->channelCount > HBB_MAX_CHANNELS ? HBB_MAX_CHANNELS : s->channelCount;
    put_u8(w, nc);
    for (uint8_t i = 0; i < nc; i++) {
        put_u16(w, s->channels[i]);
    }
    uint8_t const ns = s->servoCount > HBB_MAX_SERVOS ? HBB_MAX_SERVOS : s->servoCount;
    put_u8(w, ns);
    for (uint8_t i = 0; i < ns; i++) {
        put_u16(w, s->servos[i]);
    }
    put_u8(w, s->linkValid ? 1U : 0U);
    put_u16(w, (uint16_t)s->rssi1Dbm);
    put_u16(w, (uint16_t)s->rssi2Dbm);
    put_u8(w, s->linkQuality);
    put_u8(w, (uint8_t)s->snrDb);
    put_u16(w, (uint16_t)s->downRssiDbm);
    put_u8(w, s->downLinkQuality);
    return end(w, start, was);
}

bool hbb_put_stats(HbbWriter *w, HbbStats const *s) {
    bool const was = w->overflow;
    size_t const start = begin(w, HBB_STATS);
    put_u32(w, s->tickMs);
    put_u32(w, s->droppedRecords);
    put_u32(w, s->droppedBytes);
    put_u32(w, s->imuMeasuredMilliHz);
    put_u32(w, s->flashDroppedBytes);
    return end(w, start, was);
}

/* ---- Reading ---- */

bool hbb_next(uint8_t const *data, size_t size, size_t *pos, HbbRecord *rec) {
    if (*pos > size || size - *pos < HBB_RECORD_HEADER_BYTES) {
        return false;
    }
    uint8_t const *p = &data[*pos];
    uint16_t const len = (uint16_t)(p[1] | (uint16_t)p[2] << 8);
    if (size - *pos - HBB_RECORD_HEADER_BYTES < len) {
        return false;
    }
    rec->type = p[0];
    rec->len = len;
    rec->payload = &p[HBB_RECORD_HEADER_BYTES];
    *pos += HBB_RECORD_HEADER_BYTES + len;
    return true;
}

/* Reads fields in order; `bad` once one runs past the end. */
typedef struct {
    uint8_t const *p;
    size_t len;
    size_t at;
    bool bad;
} Cursor;

static Cursor cursor(HbbRecord const *rec) {
    Cursor c = {rec->payload, rec->len, 0U, false};
    return c;
}

static void get_bytes(Cursor *c, void *dst, size_t n) {
    if (c->bad || c->len - c->at < n) {
        c->bad = true;
        memset(dst, 0, n);
        return;
    }
    memcpy(dst, &c->p[c->at], n);
    c->at += n;
}

static uint8_t get_u8(Cursor *c) {
    uint8_t v;
    get_bytes(c, &v, 1U);
    return v;
}

static uint16_t get_u16(Cursor *c) {
    uint8_t b[2];
    get_bytes(c, b, 2U);
    return (uint16_t)(b[0] | (uint16_t)b[1] << 8);
}

static uint32_t get_u32(Cursor *c) {
    uint8_t b[4];
    get_bytes(c, b, 4U);
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

static float get_f32(Cursor *c) {
    uint32_t const u = get_u32(c);
    float v;
    memcpy(&v, &u, 4U);
    return v;
}

static void get_string(Cursor *c, char *dst, size_t field) {
    get_bytes(c, dst, field);
    dst[field - 1U] = '\0';
}

bool hbb_get_header(HbbRecord const *rec, HbbHeader *out) {
    if (rec->type != HBB_HEADER) {
        return false;
    }
    Cursor c = cursor(rec);
    char magic[sizeof(HBB_MAGIC)];
    get_bytes(&c, magic, sizeof(magic));
    if (c.bad || memcmp(magic, HBB_MAGIC, sizeof(magic)) != 0) {
        return false;
    }
    out->version = get_u16(&c);
    get_string(&c, out->board, sizeof(out->board));
    get_string(&c, out->firmware, sizeof(out->firmware));
    out->startMs = get_u32(&c);
    out->imuRateHz = get_u32(&c);
    out->imuMeasuredMilliHz = get_u32(&c);
    out->framePeriodUs = get_u32(&c);
    out->accelGPerLsb = get_f32(&c);
    out->gyroDpsPerLsb = get_f32(&c);
    for (int r = 0; r < 3; r++) {
        for (int k = 0; k < 3; k++) {
            out->chipToBoard[r][k] = get_f32(&c);
        }
    }
    for (int r = 0; r < 3; r++) {
        for (int k = 0; k < 3; k++) {
            out->rotation[r][k] = get_f32(&c);
        }
    }
    out->calibrated = get_u8(&c) != 0U;
    for (int i = 0; i < 3; i++) {
        out->gyroBiasDps[i] = get_f32(&c);
    }
    return !c.bad;
}

bool hbb_get_imu(HbbRecord const *rec, HbbImu *out) {
    if (rec->type != HBB_IMU) {
        return false;
    }
    Cursor c = cursor(rec);
    out->first = get_u32(&c);
    out->tickMs = get_u32(&c);
    out->overflowed = (get_u8(&c) & 1U) != 0U;
    (void)get_u8(&c);
    out->count = get_u16(&c);
    out->samples = &rec->payload[c.at];
    return !c.bad && rec->len - c.at >= (size_t)out->count * 12U;
}

void hbb_imu_sample(HbbImu const *imu, uint16_t i, int16_t out[6]) {
    uint8_t const *p = &imu->samples[(size_t)i * 12U];
    for (int k = 0; k < 6; k++) {
        out[k] = (int16_t)(uint16_t)(p[2 * k] | (uint16_t)p[2 * k + 1] << 8);
    }
}

bool hbb_get_state(HbbRecord const *rec, HbbState *out) {
    if (rec->type != HBB_STATE) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    Cursor c = cursor(rec);
    out->tickMs = get_u32(&c);
    out->pitchDeg = (float)(int16_t)get_u16(&c) / 100.0f;
    out->rollDeg = (float)(int16_t)get_u16(&c) / 100.0f;
    out->pitchRateDps = (float)(int16_t)get_u16(&c) / 10.0f;
    out->rollRateDps = (float)(int16_t)get_u16(&c) / 10.0f;
    out->attitudeStatus = get_u8(&c);
    out->trust = (float)get_u8(&c) / 255.0f;
    out->rxStatus = get_u8(&c);
    out->pitchMode = get_u8(&c);
    out->pitchTarget = get_u16(&c);
    uint8_t const nc = get_u8(&c);
    for (uint8_t i = 0; i < nc; i++) {
        uint16_t const v = get_u16(&c);
        if (i < HBB_MAX_CHANNELS) {
            out->channels[i] = v;
        }
    }
    out->channelCount = nc > HBB_MAX_CHANNELS ? HBB_MAX_CHANNELS : nc;
    uint8_t const ns = get_u8(&c);
    for (uint8_t i = 0; i < ns; i++) {
        uint16_t const v = get_u16(&c);
        if (i < HBB_MAX_SERVOS) {
            out->servos[i] = v;
        }
    }
    out->servoCount = ns > HBB_MAX_SERVOS ? HBB_MAX_SERVOS : ns;
    out->linkValid = get_u8(&c) != 0U;
    out->rssi1Dbm = (int16_t)get_u16(&c);
    out->rssi2Dbm = (int16_t)get_u16(&c);
    out->linkQuality = get_u8(&c);
    out->snrDb = (int8_t)get_u8(&c);
    out->downRssiDbm = (int16_t)get_u16(&c);
    out->downLinkQuality = get_u8(&c);
    return !c.bad;
}

bool hbb_get_stats(HbbRecord const *rec, HbbStats *out) {
    if (rec->type != HBB_STATS) {
        return false;
    }
    Cursor c = cursor(rec);
    out->tickMs = get_u32(&c);
    out->droppedRecords = get_u32(&c);
    out->droppedBytes = get_u32(&c);
    out->imuMeasuredMilliHz = get_u32(&c);
    out->flashDroppedBytes = get_u32(&c);
    return !c.bad;
}

bool hbb_get_params(HbbRecord const *rec, uint16_t *count) {
    if (rec->type != HBB_PARAMS || rec->len < 2U) {
        return false;
    }
    *count = (uint16_t)(rec->payload[0] | (uint16_t)rec->payload[1] << 8);
    return true;
}

bool hbb_param_next(HbbRecord const *rec, size_t *pos, char *name, size_t nameCap, uint32_t *value) {
    Cursor c = cursor(rec);
    c.at = *pos == 0U ? 2U : *pos;
    uint8_t const n = get_u8(&c);
    if (c.bad || c.len - c.at < (size_t)n + 4U) {
        return false;
    }
    size_t const keep = n < nameCap - 1U ? n : nameCap - 1U;
    memcpy(name, &c.p[c.at], keep);
    name[keep] = '\0';
    c.at += n;
    *value = get_u32(&c);
    *pos = c.at;
    return !c.bad;
}
