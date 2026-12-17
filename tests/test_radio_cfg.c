/* PC tests for lib/radio_cfg (#76): chunking both ways, every message,
   retries, and the refusals, over the real settings store on a RAM flash
   that counts its writes. Requests are built as a radio script would. */
#include "radio_cfg.h"

#include "params.h"
#include "params_backend.h"
#include "fake_radio_actions.h"

#include <stdio.h>
#include <string.h>

static int failures;

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

/* ---- Flash: RAM, counting writes ---- */

static uint8_t flash[PARAMS_REGION_SIZE];
static int flashWrites;

void params_backend_read(uint32_t offset, void *dest, uint32_t len) {
    memcpy(dest, &flash[offset], len);
}

bool params_backend_write(uint32_t const *src, uint32_t len) {
    flashWrites++;
    memset(flash, 0xFF, sizeof(flash));
    memcpy(flash, src, len);
    return true;
}

static void fresh_board(void) {
    memset(flash, 0xFF, sizeof(flash));
    flashWrites = 0;
    params_init();
}

/* ---- A radio ---- */

static radio_link_t const sport = {"sport", 6U};
static radio_link_t const crsf = {"crsf", 58U};

/* Sends a request in chunks of `link`'s size, as a script would. The
   last chunk is padded to the full size, as an S.Port frame is. */
static void send_request(radio_link_t const *link, uint8_t version, uint8_t type, uint8_t id,
                         uint8_t const *body, uint8_t bodyLen) {
    uint8_t msg[64];
    msg[0] = version;
    msg[1] = type;
    msg[2] = id;
    msg[3] = bodyLen;
    if (bodyLen > 0U) {
        memcpy(&msg[4], body, bodyLen);
    }
    uint8_t const total = (uint8_t)(4U + bodyLen);
    uint8_t const room = (uint8_t)(link->max_chunk - 1U);
    uint8_t seq = 5U; /* any start: the radio picks it */
    for (uint8_t sent = 0; sent < total; sent = (uint8_t)(sent + room)) {
        uint8_t chunk[64];
        memset(chunk, 0, sizeof(chunk));
        chunk[0] = (uint8_t)((sent == 0U ? 0x80U : 0U) | (seq & 0x0FU));
        uint8_t const n = (uint8_t)((total - sent) < room ? (total - sent) : room);
        memcpy(&chunk[1], &msg[sent], n);
        radio_cfg_handle_chunk(link, chunk, link->max_chunk);
        seq++;
    }
}

/* The reply, put back together from its chunks; checks the chunk bytes
   on the way. Returns the message length, 0 for none or a broken one. */
static uint8_t reply[300];
static bool chunksGood;

static uint16_t take_reply(radio_link_t const *link) {
    uint16_t len = 0U;
    uint8_t chunk[64];
    uint8_t n;
    uint8_t seq = 0U;
    chunksGood = true;
    while ((n = radio_cfg_take_chunk(link, chunk)) > 0U) {
        chunksGood = chunksGood && n <= link->max_chunk && ((chunk[0] & 0x80U) != 0U) == (len == 0U) &&
                     (chunk[0] & 0x0FU) == (seq & 0x0FU);
        seq++;
        memcpy(&reply[len], &chunk[1], (size_t)(n - 1U));
        len = (uint16_t)(len + n - 1U);
    }
    return len;
}

static uint16_t ask(radio_link_t const *link, uint8_t type, uint8_t id, uint8_t const *body, uint8_t bodyLen) {
    send_request(link, RADIO_CFG_VERSION, type, id, body, bodyLen);
    return take_reply(link);
}

static uint8_t status_of(uint16_t len) {
    return len >= 5U ? reply[4] : 0xFFU;
}

static uint16_t u16_at(uint16_t i) {
    return (uint16_t)(reply[i] | (reply[i + 1U] << 8));
}

static uint32_t u32_at(uint16_t i) {
    return (uint32_t)u16_at(i) | ((uint32_t)u16_at((uint16_t)(i + 2U)) << 16);
}

static uint8_t nextId = 1U;

static uint8_t set_value(radio_link_t const *link, ParamId id, uint32_t value) {
    uint8_t const body[6] = {(uint8_t)id, (uint8_t)(id >> 8), (uint8_t)value, (uint8_t)(value >> 8),
                             (uint8_t)(value >> 16), (uint8_t)(value >> 24)};
    return status_of(ask(link, RADIO_CFG_SET_VALUE, nextId++, body, 6U));
}

static uint32_t get(ParamId id) {
    uint32_t v = 0xDEADBEEFU;
    param_get_u32(id, &v);
    return v;
}

/* ---- Tests ---- */

static void test_info(void) {
    fresh_board();
    uint16_t const len = ask(&sport, RADIO_CFG_INFO, nextId++, NULL, 0U);
    check("Info over S.Port: chunk bytes in order", chunksGood);
    check("reply header: version, type | 0x80, id, body length",
          reply[0] == RADIO_CFG_VERSION && reply[1] == (RADIO_CFG_INFO | 0x80U) && reply[2] == nextId - 1U &&
              reply[3] == len - 4U);
    check("status ok", status_of(len) == PARAM_OK);
    check("version, capabilities (RunAction), nothing unsaved",
          reply[5] == RADIO_CFG_VERSION && reply[6] == RADIO_CFG_CAP_RUN_ACTION && reply[7] == 0U);
    check("setting count", u16_at(8) == PARAM_COUNT);
    check("max message length 255", reply[10] == 255U);
    /* tests/stubs/board_features.h: UART A-D, I2C D and H. */
    check("UART ports A-D", u16_at(11) == 0x000FU);
    check("I2C ports D and H", u16_at(13) == ((1U << 3) | (1U << 7)));
    check("board name and fw as str",
          reply[15] == 4U && memcmp(&reply[16], "test", 4) == 0 && reply[20] == 3U &&
              memcmp(&reply[21], "abc", 3) == 0 && len == 24U);

    uint16_t const len2 = ask(&crsf, RADIO_CFG_INFO, nextId++, NULL, 0U);
    check("Info over CRSF: one chunk, same reply", chunksGood && len2 == len && reply[8] == (PARAM_COUNT & 0xFFU));
}

static void test_param_meta(void) {
    fresh_board();
    bool allFit = true;
    for (uint16_t id = 0; id < PARAM_COUNT; id++) {
        uint8_t const body[2] = {(uint8_t)id, (uint8_t)(id >> 8)};
        uint16_t const len = ask(&crsf, RADIO_CFG_PARAM_META, nextId++, body, 2U);
        if (status_of(len) != PARAM_OK || u16_at(5) != id) {
            printf("        %s: status 0x%02X\n", g_paramDefs[id].name, status_of(len));
            allFit = false;
        }
    }
    check("every setting's ParamMeta fits one reply", allFit);

    uint8_t const rate[2] = {(uint8_t)PARAM_SERVO_RATE, (uint8_t)(PARAM_SERVO_RATE >> 8)};
    uint16_t len = ask(&sport, RADIO_CFG_PARAM_META, nextId++, rate, 2U);
    /* id(5) type(7) kind(8) unit(9) flags(10) min(11) max(15) default(19) name(23) */
    char const *choices = g_paramDefs[PARAM_SERVO_RATE].choices;
    uint8_t const nameLen = reply[23];
    check("servo_rate: u32, enum, reboot",
          reply[7] == 0U && reply[8] == PARAM_KIND_ENUM && (reply[10] & PARAM_FLAG_REBOOT) != 0U);
    check("servo_rate: name, then the choice string as lib/params has it",
          nameLen == 10U && memcmp(&reply[24], "servo_rate", 10) == 0 && reply[34] == strlen(choices) &&
              memcmp(&reply[35], choices, strlen(choices)) == 0 && len == 35U + strlen(choices));

    uint8_t const gyro[2] = {(uint8_t)PARAM_IMU_GYRO_X, (uint8_t)(PARAM_IMU_GYRO_X >> 8)};
    ask(&crsf, RADIO_CFG_PARAM_META, nextId++, gyro, 2U);
    check("imu.gyro.x: i32, min -20000 in two's complement",
          reply[7] == 1U && (int32_t)u32_at(11) == -20000 && u32_at(15) == 20000U);

    uint8_t const mag[2] = {(uint8_t)PARAM_MAG_PORT, (uint8_t)(PARAM_MAG_PORT >> 8)};
    ask(&crsf, RADIO_CFG_PARAM_META, nextId++, mag, 2U);
    uint16_t const choicesAt = (uint16_t)(24U + reply[23]);
    check("mag.port: kind port, min says I2C, no choices",
          reply[8] == PARAM_KIND_PORT && u32_at(11) == PARAM_PORT_TRANSPORT_I2C && reply[choicesAt] == 0U);

    uint8_t const input[2] = {(uint8_t)PARAM_INPUT_PORT, (uint8_t)(PARAM_INPUT_PORT >> 8)};
    ask(&crsf, RADIO_CFG_PARAM_META, nextId++, input, 2U);
    check("input.port carries the not-from-radio flag", (reply[10] & PARAM_FLAG_NO_RADIO) != 0U);

    uint8_t const unknown[2] = {(uint8_t)PARAM_COUNT, (uint8_t)(PARAM_COUNT >> 8)};
    len = ask(&crsf, RADIO_CFG_PARAM_META, nextId++, unknown, 2U);
    check("unknown id: unknown_param, nothing more", status_of(len) == PARAM_ERR_UNKNOWN_PARAM && len == 5U);
}

static void test_get_values(void) {
    fresh_board();
    uint8_t const all[3] = {0U, 0U, RADIO_CFG_GET_VALUES_MAX};
    uint16_t len = ask(&sport, RADIO_CFG_GET_VALUES, nextId++, all, 3U);
    bool same = true;
    for (uint8_t i = 0; i < RADIO_CFG_GET_VALUES_MAX; i++) {
        same = same && u32_at((uint16_t)(8U + 4U * i)) == get((ParamId)i);
    }
    check("62 values over S.Port, a 252-byte body", status_of(len) == PARAM_OK && len == 4U + 4U + 248U && chunksGood);
    check("... first id, count, then every value", u16_at(5) == 0U && reply[7] == 62U && same);

    uint8_t const tooMany[3] = {0U, 0U, RADIO_CFG_GET_VALUES_MAX + 1U};
    check("63 values: bad length", status_of(ask(&crsf, RADIO_CFG_GET_VALUES, nextId++, tooMany, 3U)) ==
                                      RADIO_CFG_ERR_BAD_LENGTH);
    uint16_t const last = (uint16_t)(PARAM_COUNT - 1U);
    uint8_t const pastEnd[3] = {(uint8_t)last, (uint8_t)(last >> 8), 2U};
    check("past the last setting: bad length",
          status_of(ask(&crsf, RADIO_CFG_GET_VALUES, nextId++, pastEnd, 3U)) == RADIO_CFG_ERR_BAD_LENGTH);
    uint8_t const lastOne[3] = {(uint8_t)last, (uint8_t)(last >> 8), 1U};
    len = ask(&crsf, RADIO_CFG_GET_VALUES, nextId++, lastOne, 3U);
    check("the last setting alone", status_of(len) == PARAM_OK && u32_at(8) == get((ParamId)last));
}

static void test_set_save_revert(void) {
    fresh_board();
    check("SetValue: ok, in RAM, no flash write",
          set_value(&sport, PARAM_SERVO_RATE, 3U) == PARAM_OK && get(PARAM_SERVO_RATE) == 3U && flashWrites == 0);
    ask(&sport, RADIO_CFG_INFO, nextId++, NULL, 0U);
    check("Info: unsaved", reply[7] == 1U);
    check("SetValue i32 -150", set_value(&crsf, PARAM_IMU_GYRO_X, (uint32_t)-150) == PARAM_OK &&
                                   (int32_t)get(PARAM_IMU_GYRO_X) == -150);
    check("same checks as cfg set: choice", set_value(&crsf, PARAM_SERVO_RATE, 2U) == PARAM_ERR_CHOICE);
    check("range", set_value(&crsf, PARAM_IMU_GYRO_X, 20001U) == PARAM_ERR_RANGE);
    check("unknown id", set_value(&crsf, PARAM_COUNT, 0U) == PARAM_ERR_UNKNOWN_PARAM);
    check("not from the radio: input.protocol",
          set_value(&crsf, PARAM_INPUT_PROTOCOL, 0U) == RADIO_CFG_ERR_NOT_FROM_RADIO);
    check("not from the radio: telemetry.port",
          set_value(&crsf, PARAM_TELEMETRY_PORT, 1U) == RADIO_CFG_ERR_NOT_FROM_RADIO);
    check("a port: index, checked (I2C on H ok)", set_value(&crsf, PARAM_MAG_PORT, 7U) == PARAM_OK);
    check("a port that doesn't exist", set_value(&crsf, PARAM_MAG_PORT, 2U) == PARAM_ERR_PORT_MISSING);
    check("a port past 0xFF", set_value(&crsf, PARAM_MAG_PORT, 0x107U) == PARAM_ERR_PORT_MISSING);
    check("a port set to none (0xFF)", set_value(&crsf, PARAM_MAG_PORT, 0xFFU) == PARAM_OK &&
                                           get(PARAM_MAG_PORT) == PARAM_PORT_UNSET);

    uint16_t len = ask(&crsf, RADIO_CFG_SAVE, nextId++, NULL, 0U);
    check("Save: ok, one flash write", status_of(len) == PARAM_OK && len == 5U && flashWrites == 1);
    ask(&crsf, RADIO_CFG_INFO, nextId++, NULL, 0U);
    check("Info: nothing unsaved", reply[7] == 0U);

    set_value(&crsf, PARAM_SERVO_RATE, 1U);
    len = ask(&crsf, RADIO_CFG_REVERT, nextId++, NULL, 0U);
    check("Revert: ok, the saved value back, no flash write",
          status_of(len) == PARAM_OK && get(PARAM_SERVO_RATE) == 3U && flashWrites == 1);
}

static void test_retry(void) {
    fresh_board();
    set_value(&crsf, PARAM_SERVO_RATE, 3U);
    uint8_t const id = nextId++;
    ask(&crsf, RADIO_CFG_SAVE, id, NULL, 0U);
    param_set_u32(PARAM_SERVO_RATE, 1U); /* another writer, meanwhile */
    uint16_t const len = ask(&crsf, RADIO_CFG_SAVE, id, NULL, 0U);
    check("a retried Save gets its reply again", status_of(len) == PARAM_OK && reply[2] == id);
    check("... and doesn't save a second time", flashWrites == 1 && param_unsaved());

    ask(&crsf, RADIO_CFG_SAVE, nextId++, NULL, 0U);
    check("a new id is a new Save", flashWrites == 2);

    /* Half a reply taken, then the radio retries: from the start. */
    uint8_t const getId = nextId++;
    uint8_t const body[3] = {0U, 0U, 10U};
    send_request(&sport, RADIO_CFG_VERSION, RADIO_CFG_GET_VALUES, getId, body, 3U);
    uint8_t chunk[8];
    radio_cfg_take_chunk(&sport, chunk);
    radio_cfg_take_chunk(&sport, chunk);
    send_request(&sport, RADIO_CFG_VERSION, RADIO_CFG_GET_VALUES, getId, body, 3U);
    check("a retry after a lost chunk: the whole reply again",
          take_reply(&sport) == 4U + 4U + 40U && chunksGood && reply[7] == 10U);
}

static void test_chunks(void) {
    fresh_board();
    check("nothing to take before a request", radio_cfg_take_chunk(&crsf, reply) == 0U);
    ask(&crsf, RADIO_CFG_INFO, nextId++, NULL, 0U);
    check("a reply only goes to its own link", radio_cfg_take_chunk(&sport, reply) == 0U);

    /* SetValue over S.Port is two chunks; skip a sequence number. */
    uint8_t const first[6] = {0x80U | 3U, RADIO_CFG_VERSION, RADIO_CFG_SET_VALUE, nextId++, 6U, PARAM_SERVO_RATE};
    uint8_t const gap[6] = {5U, 0U, 3U, 0U, 0U, 0U};
    radio_cfg_handle_chunk(&sport, first, 6U);
    radio_cfg_handle_chunk(&sport, gap, 6U);
    check("a gap in the sequence drops the request", take_reply(&sport) == 0U && get(PARAM_SERVO_RATE) == 0U);

    uint8_t const second[6] = {4U, 0U, 3U, 0U, 0U, 0U};
    radio_cfg_handle_chunk(&sport, second, 6U);
    check("a chunk with no start is ignored", take_reply(&sport) == 0U);

    radio_cfg_handle_chunk(&sport, first, 6U);
    radio_cfg_handle_chunk(&sport, second, 6U);
    check("in order: applied", status_of(take_reply(&sport)) == PARAM_OK && get(PARAM_SERVO_RATE) == 3U);

    uint8_t const wraps[6] = {0x80U | 15U, RADIO_CFG_VERSION, RADIO_CFG_SET_VALUE, nextId++, 6U, PARAM_SERVO_RATE};
    uint8_t const wrapped[6] = {0U, 0U, 1U, 0U, 0U, 0U};
    radio_cfg_handle_chunk(&sport, wraps, 6U);
    radio_cfg_handle_chunk(&sport, wrapped, 6U);
    check("the sequence wraps from 15 to 0", status_of(take_reply(&sport)) == PARAM_OK && get(PARAM_SERVO_RATE) == 1U);

    send_request(&crsf, 2U, RADIO_CFG_INFO, nextId++, NULL, 0U);
    check("bad version: refused", status_of(take_reply(&crsf)) == RADIO_CFG_ERR_BAD_VERSION);
    check("unknown type: refused", status_of(ask(&crsf, 0x42U, nextId++, NULL, 0U)) == RADIO_CFG_ERR_UNKNOWN_TYPE);
    uint8_t const extra[1] = {0U};
    check("Info with a body: bad length", status_of(ask(&crsf, RADIO_CFG_INFO, nextId++, extra, 1U)) ==
                                              RADIO_CFG_ERR_BAD_LENGTH);
    uint8_t big[40];
    memset(big, 0, sizeof(big));
    check("a body longer than any request: bad length",
          status_of(ask(&sport, RADIO_CFG_SET_VALUE, nextId++, big, sizeof(big))) == RADIO_CFG_ERR_BAD_LENGTH);
}

/* RunAction and ActionStatus (#180), over the played-out compass. */
static uint8_t run_action(radio_link_t const *link, uint8_t action, uint8_t id, uint8_t *result) {
    uint8_t const body[1] = {action};
    uint16_t const len = ask(link, RADIO_CFG_RUN_ACTION, id, body, 1U);
    *result = len >= 6U ? reply[5] : 0xFFU;
    return status_of(len);
}

static uint16_t mag_status(radio_link_t const *link) {
    uint8_t const body[1] = {RADIO_ACTION_GROUP_MAG};
    return ask(link, RADIO_CFG_ACTION_STATUS, nextId++, body, 1U);
}

static void test_actions(void) {
    fresh_board();
    fake_actions_reset();
    uint8_t result = 0xFFU;

    uint16_t len = mag_status(&sport);
    /* group(5) state(6) flags(7) total(8) heading(10) samples(12) rejected(14) coverage(16) cells(17)
       radius(21) residual(23) vertical(25) */
    check("ActionStatus mag, idle: a 21-byte record after the group, over S.Port", status_of(len) == PARAM_OK &&
          chunksGood && len == 4U + 1U + 1U + RADIO_MAG_STATUS_LEN && reply[5] == RADIO_ACTION_GROUP_MAG &&
          reply[6] == RADIO_MAG_STATE_IDLE);
    check("...compass found, not calibrated, field 49.0 uT",
          reply[7] == RADIO_MAG_FLAG_FOUND && u16_at(8) == 490U);

    uint8_t const startId = nextId++;
    check("RunAction start: ok, result ok",
          run_action(&crsf, RADIO_ACTION_MAG_CAL_START, startId, &result) == PARAM_OK && result == RADIO_ACTION_OK &&
              len > 0U);
    check("...a retry gets the reply again, not a second start",
          run_action(&crsf, RADIO_ACTION_MAG_CAL_START, startId, &result) == PARAM_OK && fake_actions_runs == 1);

    len = mag_status(&crsf);
    check("calibrating: state, coverage 25 %, six of 24 sectors", reply[6] == RADIO_MAG_STATE_CALIBRATING &&
          reply[16] == 25U && u32_at(17) == 0x3FU);
    mag_status(&crsf);
    check("...a fit once 250 samples are in: radius 48.2, residual 1.4 %",
          (reply[7] & RADIO_MAG_FLAG_FITTED) != 0U && u16_at(21) == 482U && u16_at(23) == 14U);
    mag_status(&crsf);
    mag_status(&crsf);
    check("...all 24 sectors", reply[16] == 100U && u32_at(17) == 0xFFFFFFUL);

    check("flat turn before a calibration: NOT_CALIBRATED",
          (fake_actions_reset(), run_action(&crsf, RADIO_ACTION_MAG_LEVEL_START, nextId++, &result)) == PARAM_OK &&
              result == RADIO_ACTION_NOT_CALIBRATED);

    fake_actions_cal_stops_at = 50U;
    run_action(&crsf, RADIO_ACTION_MAG_CAL_START, nextId++, &result);
    mag_status(&crsf);
    mag_status(&crsf);
    mag_status(&crsf);
    run_action(&crsf, RADIO_ACTION_MAG_CAL_FINISH, nextId++, &result);
    check("finish at 50 %: NOT_TURNED, in the result byte", result == RADIO_ACTION_NOT_TURNED);

    fake_actions_cal_stops_at = 100U;
    run_action(&crsf, RADIO_ACTION_MAG_CAL_START, nextId++, &result);
    for (int i = 0; i < 4; i++) {
        mag_status(&crsf);
    }
    run_action(&crsf, RADIO_ACTION_MAG_CAL_FINISH, nextId++, &result);
    len = mag_status(&crsf);
    check("finish at 100 %: OK; calibrated, a heading of 123.4", result == RADIO_ACTION_OK &&
          (reply[7] & RADIO_MAG_FLAG_CALIBRATED) != 0U && (reply[7] & RADIO_MAG_FLAG_HEADING) != 0U &&
          u16_at(10) == 1234U);

    run_action(&crsf, RADIO_ACTION_MAG_LEVEL_START, nextId++, &result);
    len = mag_status(&crsf);
    check("flat turn: its state, 12 sectors (3 of them after a quarter)", result == RADIO_ACTION_OK &&
          reply[6] == RADIO_MAG_STATE_LEVEL_TURN && u32_at(17) == 0x7U);

    check("unknown action: refused",
          run_action(&crsf, 0x7FU, nextId++, &result) == RADIO_CFG_ERR_UNKNOWN_ACTION && result == 0xFFU);
    uint8_t const other[1] = {0x09U};
    check("unknown status group: refused",
          status_of(ask(&crsf, RADIO_CFG_ACTION_STATUS, nextId++, other, 1U)) == RADIO_CFG_ERR_UNKNOWN_ACTION);
    check("RunAction without its byte: bad length",
          status_of(ask(&crsf, RADIO_CFG_RUN_ACTION, nextId++, NULL, 0U)) == RADIO_CFG_ERR_BAD_LENGTH);

    fake_actions_available = false;
    ask(&crsf, RADIO_CFG_INFO, nextId++, NULL, 0U);
    check("a board without actions: no RunAction bit in Info", reply[6] == 0U);
    check("...RunAction refused",
          run_action(&crsf, RADIO_ACTION_MAG_CAL_START, nextId++, &result) == RADIO_CFG_ERR_UNKNOWN_ACTION);
    fake_actions_reset();
}

int main(void) {
    radio_cfg_init("test", "abc");
    test_info();
    test_param_meta();
    test_get_values();
    test_set_save_revert();
    test_retry();
    test_chunks();
    test_actions();
    printf(failures ? "FAILED\n" : "passed\n");
    return failures ? 1 : 0;
}
