/* PC tests for lib/params/params.c (#107): the stored record (load,
   migration, CRC) and the checks every write goes through. params.c is
   included whole, so the test sees its private functions; its flash is a
   RAM array behind params_backend.h. A restart is params_init() again. */
#include "params.c"

#include <stdio.h>

static int failures;

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

/* ---- Flash: a RAM copy of the region, as params_backend.h describes ---- */

static uint8_t flash[PARAMS_REGION_SIZE];
static bool flashFails;
static int flashWrites;

void params_backend_read(uint32_t offset, void *dest, uint32_t len) {
    memcpy(dest, &flash[offset], len);
}

bool params_backend_write(uint32_t const *src, uint32_t len) {
    if (flashFails) {
        return false;
    }
    flashWrites++;
    memset(flash, 0xFF, sizeof(flash)); /* erase */
    memcpy(flash, src, len);
    return true;
}

static void erase(void) {
    memset(flash, 0xFF, sizeof(flash));
    flashFails = false;
    flashWrites = 0;
}

static uint32_t get(ParamId id) {
    uint32_t v = 0xDEADBEEFU;
    param_get_u32(id, &v);
    return v;
}

static bool all_defaults(void) {
    for (uint16_t i = 0; i < PARAM_COUNT; i++) {
        if (get((ParamId)i) != g_paramDefs[i].defaultValue) {
            return false;
        }
    }
    return true;
}

/* A record as an older or newer firmware wrote it: `count` values, value
   i being 1000 + i, with a correct CRC. */
static void write_record(uint8_t version, uint16_t count) {
    erase();
    flash[0] = PARAMS_MAGIC;
    flash[1] = version;
    flash[2] = (uint8_t)(count & 0xFFU);
    flash[3] = (uint8_t)(count >> 8);
    for (uint16_t i = 0; i < count; i++) {
        uint32_t const v = 1000U + i;
        memcpy(&flash[PARAMS_HEADER_LEN + 4U * i], &v, 4);
    }
    uint32_t const len = PARAMS_RECORD_LEN(count);
    flash[len - 1U] = crc8_update(0U, flash, len - 1U);
}

/* ---- The record ---- */

static void test_crc(void) {
    /* CRC-8 with polynomial 0x07, initial 0: the standard check value. */
    check("CRC-8 of \"123456789\" is 0xF4", crc8_update(0U, (uint8_t const *)"123456789", 9U) == 0xF4U);
}

static void test_registry(void) {
    bool named = true;
    bool unique = true;
    for (uint16_t i = 0; i < PARAM_COUNT; i++) {
        named = named && g_paramDefs[i].name != NULL && g_paramDefs[i].name[0] != '\0';
        for (uint16_t j = 0; named && j < i; j++) {
            unique = unique && strcmp(g_paramDefs[i].name, g_paramDefs[j].name) != 0;
        }
    }
    check("every setting has a name", named);
    check("no two settings share a name", unique);

    bool defaultsAllowed = true;
    for (uint16_t i = 0; i < PARAM_COUNT; i++) {
        if (param_value_allowed((ParamId)i, g_paramDefs[i].defaultValue) != PARAM_OK) {
            printf("        default of %s is not allowed\n", g_paramDefs[i].name);
            defaultsAllowed = false;
        }
    }
    check("every default passes its own check", defaultsAllowed);
    check("find_by_name finds servo_rate", param_find_by_name("servo_rate") == PARAM_SERVO_RATE);
    check("find_by_name: unknown name is -1", param_find_by_name("nope") == -1);
}

static void test_load(void) {
    erase();
    params_init();
    check("erased flash: every setting at its default", all_defaults());

    check("a set and a save write flash once",
          param_set_u32(PARAM_SERVO_RATE, 3U) && param_save() == PARAM_OK && flashWrites == 1);
    params_init();
    check("after a restart the value is still there", get(PARAM_SERVO_RATE) == 3U);
    check("the record is as long as PARAM_COUNT says",
          flash[2] == (PARAM_COUNT & 0xFFU) && flash[3] == (PARAM_COUNT >> 8));

    flash[PARAMS_HEADER_LEN + 4U * PARAM_SERVO_RATE] ^= 0x01U;
    params_init();
    check("one flipped bit: CRC fails, every setting at its default", all_defaults());

    param_set_u32(PARAM_SERVO_RATE, 3U);
    param_save();
    flash[0] = 0x00U;
    params_init();
    check("wrong magic: defaults", all_defaults());

    write_record(6U, 40U);
    params_init();
    check("version 6: defaults", all_defaults());
}

static void test_migration(void) {
    /* Version 7 had no count: always 47 values. Its count bytes are
       whatever was there; the CRC covers them. */
    write_record(7U, PARAMS_V7_COUNT);
    flash[2] = 0x12U;
    flash[3] = 0x34U;
    uint32_t const len = PARAMS_RECORD_LEN(PARAMS_V7_COUNT);
    flash[len - 1U] = crc8_update(0U, flash, len - 1U);
    params_init();
    bool kept = true;
    for (uint16_t i = 0; i < PARAMS_V7_COUNT; i++) {
        kept = kept && get((ParamId)i) == 1000U + i;
    }
    bool rest = true;
    for (uint16_t i = PARAMS_V7_COUNT; i < PARAM_COUNT; i++) {
        rest = rest && get((ParamId)i) == g_paramDefs[i].defaultValue;
    }
    check("version 7: its 47 values kept", kept);
    check("version 7: newer settings at their defaults", rest);

    write_record(PARAMS_VERSION, 10U);
    params_init();
    check("shorter record: first 10 kept", get((ParamId)9) == 1009U);
    check("shorter record: the rest at defaults", get((ParamId)10) == g_paramDefs[10].defaultValue);

    write_record(PARAMS_VERSION, PARAM_COUNT + 5U);
    params_init();
    check("longer record (newer firmware): first PARAM_COUNT kept",
          get((ParamId)(PARAM_COUNT - 1)) == 1000U + PARAM_COUNT - 1U);

    write_record(PARAMS_VERSION, 10U);
    flash[2] = 0xFFU; /* count 0x00FF..: longer than the region */
    flash[3] = 0x7FU;
    params_init();
    check("count past the region: defaults", all_defaults());
}

static void test_failed_write(void) {
    erase();
    params_init();
    param_set_u32(PARAM_SERVO_RATE, 3U);
    flashFails = true;
    check("a failed save reports FLASH_WRITE", param_save() == PARAM_ERR_FLASH_WRITE);
    check("... RAM keeps the change", get(PARAM_SERVO_RATE) == 3U);
    check("... still unsaved", param_unsaved());
    flashFails = false;
    check("the next save writes it", param_save() == PARAM_OK && !param_unsaved() && flashWrites == 1);
    check("range write: more than 12 refused", !param_set_range(PARAM_IMU_GYRO_X, (uint32_t[13]){0}, 13U));
    check("range write: the compass calibration's 10 taken",
          param_set_range(PARAM_MAG_OFF_X, (uint32_t[10]){0}, 10U));
    check("range write: past the end refused",
          !param_set_range((ParamId)(PARAM_COUNT - 1), (uint32_t[2]){0}, 2U));
    check("unknown id refused", !param_set_u32(PARAM_COUNT, 1U) && get(PARAM_COUNT) == 0xDEADBEEFU);
}

/* ---- Set then save (#149) ---- */

static void test_set_then_save(void) {
    erase();
    params_init();
    check("after start: nothing unsaved", !param_unsaved());

    check("a set changes RAM at once", param_set_u32(PARAM_SERVO_RATE, 3U) && get(PARAM_SERVO_RATE) == 3U);
    check("... writes no flash", flashWrites == 0);
    check("... and is unsaved", param_unsaved());
    params_init();
    check("a restart without a save drops it", get(PARAM_SERVO_RATE) == 0U && !param_unsaved());

    check("setting the value it already has: nothing unsaved",
          param_set_u32(PARAM_SERVO_RATE, 0U) && !param_unsaved());
    check("save with nothing unsaved: OK, no flash write", param_save() == PARAM_OK && flashWrites == 0);

    param_set_u32(PARAM_SERVO_RATE, 3U);
    param_save();
    check("a save clears unsaved", !param_unsaved() && flashWrites == 1);

    param_set_u32(PARAM_SERVO_RATE, 4U);
    param_set_u32(PARAM_IMU_GYRO_X, (uint32_t)-5);
    check("revert drops every pending change",
          param_revert() == PARAM_OK && get(PARAM_SERVO_RATE) == 3U && get(PARAM_IMU_GYRO_X) == 0U);
    check("... and clears unsaved, without a flash write", !param_unsaved() && flashWrites == 1);

    erase();
    params_init();
    param_set_u32(PARAM_SERVO_RATE, 3U);
    check("revert with no record: defaults", param_revert() == PARAM_OK && all_defaults());

    /* A save or revert in another task: what a set, save or revert sees
       while it runs. */
    param_set_u32(PARAM_SERVO_RATE, 3U);
    s_writing = true;
    check("a set during a save: refused, value unchanged",
          !param_set_u32(PARAM_SERVO_RATE, 4U) && get(PARAM_SERVO_RATE) == 3U);
    check("a checked set during a save: BUSY", param_set_checked(PARAM_SERVO_RATE, 0U) == PARAM_ERR_BUSY);
    check("a second save: BUSY", param_save() == PARAM_ERR_BUSY);
    check("a revert: BUSY", param_revert() == PARAM_ERR_BUSY);
    s_writing = false;
    check("afterwards a set works again", param_set_u32(PARAM_SERVO_RATE, 4U));
}

/* ---- The checks ---- */

static void test_values(void) {
    erase();
    params_init();
    check("enum: listed value ok", param_set_checked(PARAM_SERVO_RATE, 3U) == PARAM_OK);
    check("enum: value not listed (2) refused", param_set_checked(PARAM_SERVO_RATE, 2U) == PARAM_ERR_CHOICE);
    check("... and not written", get(PARAM_SERVO_RATE) == 3U);
    check("enum: a digit inside a label (\"50 Hz\") isn't a choice",
          param_set_checked(PARAM_SERVO_RATE, 50U) == PARAM_ERR_CHOICE);
    check("bool: 2 refused", param_set_checked(PARAM_IMU_CALIBRATED, 2U) == PARAM_ERR_BOOL);
    check("signed: -20000 ok", param_set_checked(PARAM_IMU_GYRO_X, (uint32_t)-20000) == PARAM_OK);
    check("signed: -20001 refused", param_set_checked(PARAM_IMU_GYRO_X, (uint32_t)-20001) == PARAM_ERR_RANGE);
    check("signed: 20001 refused", param_set_checked(PARAM_IMU_GYRO_X, 20001U) == PARAM_ERR_RANGE);
    check("port through the plain path refused", param_set_checked(PARAM_GPS_PORT, 1U) == PARAM_ERR_FORMAT);
    check("unknown id", param_set_checked(PARAM_COUNT, 0U) == PARAM_ERR_UNKNOWN_PARAM);
    bool codes = true;
    for (int r = 0; r < PARAM_RESULT_COUNT; r++) {
        char const *code = param_result_code((ParamResult)r);
        codes = codes && code != NULL && code[0] != '\0';
        for (int q = 0; codes && q < r; q++) {
            codes = strcmp(code, param_result_code((ParamResult)q)) != 0;
        }
    }
    check("every result has its own code (part of `cfg`)", codes);
}

static void test_outputs(void) {
    erase();
    params_init();
    ParamId const min = param_output_slot_id(2, PARAM_OUTPUT_FIELD_MIN);
    ParamId const center = param_output_slot_id(2, PARAM_OUTPUT_FIELD_CENTER);
    ParamId const max = param_output_slot_id(2, PARAM_OUTPUT_FIELD_MAX);
    ParamId const rev = param_output_slot_id(2, PARAM_OUTPUT_FIELD_REVERSED);
    check("slot ids follow each other", center == min + 1 && max == min + 2 && rev == min + 3);
    check("center 1600 ok", param_set_checked(center, 1600U) == PARAM_OK);
    check("center above max refused", param_set_checked(center, 2100U) == PARAM_ERR_ORDER);
    check("min above center refused", param_set_checked(min, 1700U) == PARAM_ERR_ORDER);
    check("min equal to center ok", param_set_checked(min, 1600U) == PARAM_OK);
    check("below 500 us refused", param_set_checked(max, 499U) == PARAM_ERR_RANGE);
    check("above 2500 us refused", param_set_checked(max, 2501U) == PARAM_ERR_RANGE);
    check("raise max first, then center", param_set_checked(max, 2400U) == PARAM_OK &&
                                              param_set_checked(center, 2200U) == PARAM_OK);
    check("reversed 2 refused", param_set_checked(rev, 2U) == PARAM_ERR_BOOL);
    check("another slot untouched", get(param_output_slot_id(3, PARAM_OUTPUT_FIELD_CENTER)) == 1500U);
}

static void test_ports(void) {
    erase();
    params_init();
    /* Defaults (tests/stubs/board_features.h): gps on C and input on A,
       both direct; telemetry and mag unset. */
    check("telemetry on C (gps's) refused",
          param_set_port(PARAM_TELEMETRY_PORT, 2U, PARAM_PORT_TRANSPORT_UART) == PARAM_ERR_PORT_CLAIMED);
    check("telemetry on B ok", param_set_port(PARAM_TELEMETRY_PORT, 1U, PARAM_PORT_TRANSPORT_UART) == PARAM_OK);
    check("gps may keep its own port", param_set_port(PARAM_GPS_PORT, 2U, PARAM_PORT_TRANSPORT_UART) == PARAM_OK);
    check("gps on B ok: telemetry isn't direct",
          param_set_port(PARAM_GPS_PORT, 1U, PARAM_PORT_TRANSPORT_UART) == PARAM_OK);
    check("port E doesn't exist here",
          param_set_port(PARAM_TELEMETRY_PORT, 4U, PARAM_PORT_TRANSPORT_UART) == PARAM_ERR_PORT_MISSING);
    check("past the last letter", param_set_port(PARAM_TELEMETRY_PORT, 9U, PARAM_PORT_TRANSPORT_UART) ==
                                      PARAM_ERR_PORT_MISSING);
    check("H is I2C only: as UART missing",
          param_set_port(PARAM_MAG_PORT, 7U, PARAM_PORT_TRANSPORT_UART) == PARAM_ERR_PORT_MISSING);
    check("mag on H over I2C ok", param_set_port(PARAM_MAG_PORT, 7U, PARAM_PORT_TRANSPORT_I2C) == PARAM_OK);
    check("clearing a port never collides",
          param_set_port(PARAM_TELEMETRY_PORT, PARAM_PORT_UNSET, PARAM_PORT_TRANSPORT_UART) == PARAM_OK);

    /* #102: turning .source to direct checks the port too. */
    check("telemetry.port = A while telemetry is off (input has A)",
          param_set_port(PARAM_TELEMETRY_PORT, 0U, PARAM_PORT_TRANSPORT_UART) == PARAM_ERR_PORT_CLAIMED);
    check("input.source none frees A", param_set_checked(PARAM_INPUT_SOURCE, PARAM_PORT_SOURCE_NONE) == PARAM_OK);
    check("telemetry.port = A now ok", param_set_port(PARAM_TELEMETRY_PORT, 0U, PARAM_PORT_TRANSPORT_UART) == PARAM_OK);
    check("telemetry.source direct: claims A", param_set_checked(PARAM_TELEMETRY_SOURCE, PARAM_PORT_SOURCE_DIRECT) == PARAM_OK);
    check("input.source direct on A refused: telemetry has it",
          param_set_checked(PARAM_INPUT_SOURCE, PARAM_PORT_SOURCE_DIRECT) == PARAM_ERR_PORT_CLAIMED);
    check("... and nothing written", get(PARAM_INPUT_SOURCE) == PARAM_PORT_SOURCE_NONE);
    check("input.source onboard isn't a claim: ok",
          param_set_checked(PARAM_INPUT_SOURCE, PARAM_PORT_SOURCE_ONBOARD) == PARAM_OK);
    check("telemetry.source direct again (already direct): ok",
          param_set_checked(PARAM_TELEMETRY_SOURCE, PARAM_PORT_SOURCE_DIRECT) == PARAM_OK);
    check("gps.source direct on its own B: ok", param_set_checked(PARAM_GPS_SOURCE, PARAM_PORT_SOURCE_DIRECT) == PARAM_OK);
    check("only the four .port settings are ports",
          param_id_is_port_field(PARAM_GPS_PORT) && param_id_is_port_field(PARAM_TELEMETRY_PORT) &&
              !param_id_is_port_field(PARAM_GPS_SOURCE));
}

int main(void) {
    test_crc();
    test_registry();
    test_load();
    test_migration();
    test_failed_write();
    test_set_then_save();
    test_values();
    test_outputs();
    test_ports();
    printf("%s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
