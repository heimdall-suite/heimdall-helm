#include "params.h"
#include "params_backend.h"

#include "board_features.h"

#include "FreeRTOS.h"
#include "task.h"

#include <stddef.h>
#include <string.h>

/* Registry, one entry per ParamId (params.h). Positional: entry i is the
   i-th value in the stored record, so only ever append.

   This file is built by add_params.py without PlatformIO's dependency
   scan, so it can't include lib/rx, lib/servo or lib/sensors: values such
   as RX_INPUT_MODE_* and SERVO_RATE_* are written as plain numbers here
   and must be kept in step by hand. Board defaults come from
   board_features.h. */
/* One macro per ParamKind (#69), so each entry states its metadata next
   to its name and default. */
#define P_NUM(n, def, lo, hi, u, fl)                                                                 \
    {.name = (n), .type = PARAM_TYPE_U32, .defaultValue = (def), .min = (lo), .max = (hi),            \
     .choices = NULL, .kind = PARAM_KIND_NUMBER, .unit = (u), .flags = (fl)}
#define P_INT(n, def, lo, hi, u, fl)                                                                 \
    {.name = (n), .type = PARAM_TYPE_I32, .defaultValue = (uint32_t)(def), .min = (uint32_t)(lo),     \
     .max = (uint32_t)(hi), .choices = NULL, .kind = PARAM_KIND_NUMBER, .unit = (u), .flags = (fl)}
#define P_BOOL(n, def, fl)                                                                           \
    {.name = (n), .type = PARAM_TYPE_U32, .defaultValue = (def), .min = 0U, .max = 1U,                \
     .choices = NULL, .kind = PARAM_KIND_BOOL, .unit = PARAM_UNIT_NONE, .flags = (fl)}
#define P_ENUM(n, def, ch, fl)                                                                       \
    {.name = (n), .type = PARAM_TYPE_U32, .defaultValue = (def), .min = 0U, .max = 0U,                \
     .choices = (ch), .kind = PARAM_KIND_ENUM, .unit = PARAM_UNIT_NONE, .flags = (fl)}
#define P_PORT(n, def, fl)                                                                           \
    {.name = (n), .type = PARAM_TYPE_U32, .defaultValue = (def), .min = 0U, .max = 0U,                \
     .choices = NULL, .kind = PARAM_KIND_PORT, .unit = PARAM_UNIT_NONE, .flags = (fl)}
/* out<N>.min/center/max/reversed -- applied live (output.c reloads trim
   every tick). The order check stays in param_set_output(). These are the
   only output defaults: output.c has none of its own (#106). A standard
   1000/1500/2000 us servo, not reversed. */
#define P_OUT_SLOT(N)                                                                                \
    P_NUM("out" #N ".min", 1000U, PARAM_OUTPUT_PULSE_MIN_US, PARAM_OUTPUT_PULSE_MAX_US, PARAM_UNIT_US, 0U), \
    P_NUM("out" #N ".center", 1500U, PARAM_OUTPUT_PULSE_MIN_US, PARAM_OUTPUT_PULSE_MAX_US,           \
          PARAM_UNIT_US, 0U),                                                                        \
    P_NUM("out" #N ".max", 2000U, PARAM_OUTPUT_PULSE_MIN_US, PARAM_OUTPUT_PULSE_MAX_US, PARAM_UNIT_US, 0U), \
    P_BOOL("out" #N ".reversed", 0U, 0U)

#define P_FS_VALUE(N)                                                                                \
    P_NUM("out" #N ".fs_value", 1500U, PARAM_OUTPUT_PULSE_MIN_US, PARAM_OUTPUT_PULSE_MAX_US, PARAM_UNIT_US, 0U)

#define CHOICES_FS "0=hold,1=no pulses,2=value" /* PARAM_FS_* */
/* The board's voltage inputs, in board_features.h's order (battery.c). */
#if HELM_HAS_BATTERY_SENSE
#define CHOICES_BATTERY_INPUT HELM_BATTERY_INPUT_CHOICES
#else
#define CHOICES_BATTERY_INPUT "0=none"
#endif
#define CHOICES_INPUT_PROTOCOL "0=SBUS,1=CRSF"     /* RX_INPUT_MODE_* (rx.h) */
#define CHOICES_SOURCE "0=none,1=direct,2=onboard" /* ParamPortSource */
#define CHOICES_CHANNELS                                                                             \
    "1=CH1,2=CH2,3=CH3,4=CH4,5=CH5,6=CH6,7=CH7,8=CH8,9=CH9,10=CH10,11=CH11,12=CH12,13=CH13,14=CH14," \
    "15=CH15,16=CH16"
/* PARAM_SRC_* (params.h); Test is bench-only (#79) */
#if HELM_FEATURE_TEST_FUNCTION
#define CHOICES_OUTPUT_SRC "0=off," CHOICES_CHANNELS ",32=Pitch,33=Test"
#else
#define CHOICES_OUTPUT_SRC "0=off," CHOICES_CHANNELS ",32=Pitch"
#endif
#define CHOICES_CHANNEL "0=none," CHOICES_CHANNELS               /* PARAM_CH_NONE + CH1..16 */

ParamDef const g_paramDefs[PARAM_COUNT] = {
    P_NUM("test_counter", 0U, 0U, UINT32_MAX, PARAM_UNIT_NONE, PARAM_FLAG_HIDDEN),
    P_ENUM("input_mode", HELM_RX_DEFAULT_PROTOCOL_CRSF ? 1U : 0U, CHOICES_INPUT_PROTOCOL,
           PARAM_FLAG_REBOOT | PARAM_FLAG_HIDDEN | PARAM_FLAG_NO_RADIO), /* vestigial since #55, see params.h */
    /* 50 Hz on every board: it works with any servo. */
    P_ENUM("servo_rate", 0U, "0=50 Hz,1=250 Hz,3=333 Hz", PARAM_FLAG_REBOOT),

    /* .port/.protocol/.source per subsystem (#54; params.h explains). The
       defaults are the board's (board_features.h). */
    P_PORT("gps.port", HELM_GPS_DEFAULT_PORT, PARAM_FLAG_REBOOT),
    P_ENUM("gps.protocol", 0U, "0=NMEA", PARAM_FLAG_REBOOT), /* GPS_PROTOCOL_NMEA (gps.h) */
    P_ENUM("gps.source", HELM_GPS_DEFAULT_SOURCE, CHOICES_SOURCE, PARAM_FLAG_REBOOT),
    P_PORT("mag.port", HELM_MAG_DEFAULT_PORT, PARAM_FLAG_REBOOT),
    P_ENUM("mag.protocol", 0U, "0=IST8310", PARAM_FLAG_REBOOT), /* MAG_PROTOCOL_IST8310 (mag.h) */
    P_ENUM("mag.source", HELM_MAG_DEFAULT_SOURCE, CHOICES_SOURCE, PARAM_FLAG_REBOOT),

    /* Receiver and telemetry ports (#55) default to where they're wired, so a
       fresh board claims the right ports. SBUS and CRSF bind input.port
       unless input.source is none, S.Port telemetry.port likewise (#9,
       #103); the board says which ports each protocol can use. The radio's
       own link rides these, so the radio can't change them (#76). */
    P_PORT("input.port", HELM_INPUT_DEFAULT_PORT, PARAM_FLAG_REBOOT | PARAM_FLAG_NO_RADIO),
    P_ENUM("input.protocol", HELM_RX_DEFAULT_PROTOCOL_CRSF ? 1U : 0U, CHOICES_INPUT_PROTOCOL, PARAM_FLAG_REBOOT | PARAM_FLAG_NO_RADIO), /* successor of input_mode (#55) */
    P_ENUM("input.source", HELM_INPUT_DEFAULT_SOURCE, CHOICES_SOURCE, PARAM_FLAG_REBOOT | PARAM_FLAG_NO_RADIO),
    P_PORT("telemetry.port", HELM_TELEMETRY_DEFAULT_PORT, PARAM_FLAG_REBOOT | PARAM_FLAG_NO_RADIO),
    P_ENUM("telemetry.protocol", 0U, "0=S.Port", PARAM_FLAG_REBOOT | PARAM_FLAG_NO_RADIO),
    P_ENUM("telemetry.source", HELM_TELEMETRY_DEFAULT_SOURCE, CHOICES_SOURCE, PARAM_FLAG_REBOOT | PARAM_FLAG_NO_RADIO),

    /* Trim per output (#39), for HELM_PARAMS_MAX_OUTPUT_SLOTS on every board.
       N is output.c's 0-based slot index, not the silkscreen label. */
    P_OUT_SLOT(0),
    P_OUT_SLOT(1),
    P_OUT_SLOT(2),
    P_OUT_SLOT(3),
    P_OUT_SLOT(4),
    P_OUT_SLOT(5),
    /* out6/out7: only matek_h743 has them, but they need sane defaults. */
    P_OUT_SLOT(6),
    P_OUT_SLOT(7),

    /* Routing (#72): slot 1 (S4/OUT2) is Pitch, the rest pass through their
       own channel number; Pitch reads mode from CH9 and target from CH12. */
    P_ENUM("out0.src", 1U, CHOICES_OUTPUT_SRC, PARAM_FLAG_REBOOT),
    P_ENUM("out1.src", 32U, CHOICES_OUTPUT_SRC, PARAM_FLAG_REBOOT),
    P_ENUM("out2.src", 3U, CHOICES_OUTPUT_SRC, PARAM_FLAG_REBOOT),
    P_ENUM("out3.src", 4U, CHOICES_OUTPUT_SRC, PARAM_FLAG_REBOOT),
    P_ENUM("out4.src", 5U, CHOICES_OUTPUT_SRC, PARAM_FLAG_REBOOT),
    P_ENUM("out5.src", 6U, CHOICES_OUTPUT_SRC, PARAM_FLAG_REBOOT),
    P_ENUM("out6.src", 7U, CHOICES_OUTPUT_SRC, PARAM_FLAG_REBOOT),
    P_ENUM("out7.src", 8U, CHOICES_OUTPUT_SRC, PARAM_FLAG_REBOOT),
    P_ENUM("pitch.mode.ch", 9U, CHOICES_CHANNEL, PARAM_FLAG_REBOOT),
    P_ENUM("pitch.target.ch", 12U, CHOICES_CHANNEL, PARAM_FLAG_REBOOT),

    /* Issue #66 */
    P_ENUM("out0.fs", PARAM_FS_HOLD, CHOICES_FS, 0U),
    P_ENUM("out1.fs", PARAM_FS_HOLD, CHOICES_FS, 0U),
    P_ENUM("out2.fs", PARAM_FS_HOLD, CHOICES_FS, 0U),
    P_ENUM("out3.fs", PARAM_FS_HOLD, CHOICES_FS, 0U),
    P_ENUM("out4.fs", PARAM_FS_HOLD, CHOICES_FS, 0U),
    P_ENUM("out5.fs", PARAM_FS_HOLD, CHOICES_FS, 0U),
    P_ENUM("out6.fs", PARAM_FS_HOLD, CHOICES_FS, 0U),
    P_ENUM("out7.fs", PARAM_FS_HOLD, CHOICES_FS, 0U),
    P_FS_VALUE(0),
    P_FS_VALUE(1),
    P_FS_VALUE(2),
    P_FS_VALUE(3),
    P_FS_VALUE(4),
    P_FS_VALUE(5),
    P_FS_VALUE(6),
    P_FS_VALUE(7),

    /* Issue #75 */
    P_ENUM("imu.mount", 0U, "0=0,1=90,2=180,3=270", PARAM_FLAG_REBOOT),
    P_INT("imu.gyro.x", 0, -20000, 20000, PARAM_UNIT_MDPS, PARAM_FLAG_REBOOT),
    P_INT("imu.gyro.y", 0, -20000, 20000, PARAM_UNIT_MDPS, PARAM_FLAG_REBOOT),
    P_INT("imu.gyro.z", 0, -20000, 20000, PARAM_UNIT_MDPS, PARAM_FLAG_REBOOT),
    P_INT("imu.level.pitch", 0, -3000, 3000, PARAM_UNIT_CDEG, PARAM_FLAG_REBOOT),
    P_INT("imu.level.roll", 0, -3000, 3000, PARAM_UNIT_CDEG, PARAM_FLAG_REBOOT),
    P_BOOL("imu.calibrated", 0U, PARAM_FLAG_REBOOT),
    P_ENUM("battery.input", 0U, CHOICES_BATTERY_INPUT, 0U),
    /* Defaults from tests/test_attitude.c and aoa-boat-controller's gates
       (0.1/0.3 g, 5/30 deg/s). Starting points, not tuned on water. */
    P_NUM("att.tau", 5000U, 100U, 60000U, PARAM_UNIT_MS, 0U),
    P_NUM("att.lowpass", 40U, 1U, 500U, PARAM_UNIT_HZ, 0U),
    P_NUM("att.accel.full", 100U, 0U, 2000U, PARAM_UNIT_MG, 0U),
    P_NUM("att.accel.zero", 300U, 0U, 2000U, PARAM_UNIT_MG, 0U),
    P_NUM("att.turn.full", 5U, 0U, 1000U, PARAM_UNIT_DPS, 0U),
    P_NUM("att.turn.zero", 30U, 0U, 1000U, PARAM_UNIT_DPS, 0U),
    /* Issue #43: no switch until one is assigned; `log start` still works.
       A function input like pitch's, resolved in lib/mapping. */
    P_ENUM("log.record.ch", PARAM_CH_NONE, CHOICES_CHANNEL, PARAM_FLAG_REBOOT),
    /* Issue #173 */
    P_INT("imu.acc.x", 0, -300, 300, PARAM_UNIT_MG, PARAM_FLAG_REBOOT),
    P_INT("imu.acc.y", 0, -300, 300, PARAM_UNIT_MG, PARAM_FLAG_REBOOT),
    /* Issue #177 */
    P_ENUM("mag.mount", 0U, "0=0,1=90,2=180,3=270", 0U),
    P_INT("mag.off.x", 0, -200000, 200000, PARAM_UNIT_NT, 0U),
    P_INT("mag.off.y", 0, -200000, 200000, PARAM_UNIT_NT, 0U),
    P_INT("mag.off.z", 0, -200000, 200000, PARAM_UNIT_NT, 0U),
    P_NUM("mag.scale.x", 1000U, 500U, 2000U, PARAM_UNIT_PERMILLE, 0U),
    P_NUM("mag.scale.y", 1000U, 500U, 2000U, PARAM_UNIT_PERMILLE, 0U),
    P_NUM("mag.scale.z", 1000U, 500U, 2000U, PARAM_UNIT_PERMILLE, 0U),
    P_INT("mag.soft.xy", 0, -500, 500, PARAM_UNIT_PERMILLE, 0U),
    P_INT("mag.soft.xz", 0, -500, 500, PARAM_UNIT_PERMILLE, 0U),
    P_INT("mag.soft.yz", 0, -500, 500, PARAM_UNIT_PERMILLE, 0U),
    P_BOOL("mag.calibrated", 0U, 0U),
};

/* Stored record, with magic, version and CRC as aoa-boat-controller's
   ConfigStore records. Anything invalid or missing loads the defaults.

   Layout (version 8, #72), little-endian, byte offsets:
     [0] magic  [1] version  [2..3] count (u16)
     [4 .. 4+4*count)  values, positional by ParamId
     [4+4*count]       CRC-8 over every byte before it
   Because the record stores `count`, adding a setting needs no version
   change: an older record keeps its values and the new settings get
   their defaults; a newer one keeps the first PARAM_COUNT. Bump
   PARAMS_VERSION only when an existing setting changes meaning.

   Version 7 is version 8 with a fixed count of 47, so it's migrated, not
   discarded. Older versions load the defaults. */
#define PARAMS_MAGIC 0xA5U
#define PARAMS_VERSION 8U
#define PARAMS_V7_COUNT 47U
#define PARAMS_HEADER_LEN 4U
#define PARAMS_RECORD_LEN(n) (PARAMS_HEADER_LEN + (4U * (uint32_t)(n)) + 1U)

/* 4 + 4*PARAM_COUNT + 1 must fit the backend's region: 512 bytes holds
   126 params. Firmware from before #66 (256 bytes) can't read a record
   this long and starts on defaults. */
_Static_assert(PARAMS_RECORD_LEN(PARAM_COUNT) <= PARAMS_REGION_SIZE,
               "param record has outgrown PARAMS_REGION_SIZE -- grow the backend's reserved region");

/* The record, built around the cache: it has to be in RAM as one piece to
   be programmed, and is too big for a writer's stack (S.Port's task has
   512 bytes). Padded to a multiple of 32 for H7's FLASHWORD. */
#define PARAMS_RECORD_WORDS (((PARAMS_RECORD_LEN(PARAM_COUNT) + 31U) / 32U) * 8U)
static uint32_t s_record[PARAMS_RECORD_WORDS];
static uint32_t *const s_cache = &s_record[PARAMS_HEADER_LEN / 4U];

/* Several tasks can write (CLI, S.Port, later the radio's config task).
   A set takes a critical section, so it's whole when another task reads.
   A save or revert holds s_writing for its whole run, and a set or a
   second save meanwhile is refused (PARAM_ERR_BUSY): a set during a save
   would change the record while it's being programmed. */
static bool s_writing;

/* param_unsaved() (#149). */
static bool s_unsaved;

static bool write_begin(void) {
    taskENTER_CRITICAL();
    bool const ok = !s_writing;
    s_writing = true;
    taskEXIT_CRITICAL();
    return ok;
}

/* Simple CRC-8 (polynomial 0x07) -- same algorithm aoa-boat-controller's
   *ConfigStore records use. Incremental, so params_init() can check a
   record straight out of memory-mapped flash without a copy. */
static uint8_t crc8_update(uint8_t crc, uint8_t const *data, uint32_t len) {
    for (uint32_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8; bit++) {
            crc = (crc & 0x80U) ? (uint8_t)((crc << 1) ^ 0x07U) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

/* Whether flash holds a valid record (magic, a known version, its length
   inside the region, CRC), and how many values it has. Reads flash only. */
static bool record_valid(uint32_t *outCount) {
    uint8_t header[PARAMS_HEADER_LEN];
    params_backend_read(0, header, sizeof(header));
    if (header[0] != PARAMS_MAGIC) {
        return false; /* also the honest outcome on a never-written/erased region */
    }

    uint32_t count;
    if (header[1] == PARAMS_VERSION) {
        count = (uint32_t)header[2] | ((uint32_t)header[3] << 8);
    } else if (header[1] == 7U) {
        count = PARAMS_V7_COUNT;
    } else {
        return false; /* older layouts, or a meaning change: defaults */
    }
    if (PARAMS_RECORD_LEN(count) > PARAMS_REGION_SIZE) {
        return false;
    }

    uint8_t crc = crc8_update(0U, header, sizeof(header));
    for (uint32_t i = 0; i < count; i++) {
        uint32_t value;
        params_backend_read(PARAMS_HEADER_LEN + (4U * i), &value, sizeof(value));
        crc = crc8_update(crc, (uint8_t const *)&value, sizeof(value));
    }
    uint8_t storedCrc;
    params_backend_read(PARAMS_RECORD_LEN(count) - 1U, &storedCrc, 1U);
    *outCount = count;
    return storedCrc == crc;
}

/* RAM from flash: the record's values, and the default for a setting it
   doesn't have (added since it was written); every default if it isn't
   valid, all or nothing. In one critical section, so a task reading
   meanwhile (output trim, during a revert) never sees half old, half new.
   Flash is memory-mapped, so that's a few microseconds. */
static void load_from_flash(void) {
    uint32_t count = 0U;
    bool const valid = record_valid(&count);
    taskENTER_CRITICAL();
    for (uint32_t i = 0; i < PARAM_COUNT; i++) {
        if (valid && i < count) {
            params_backend_read(PARAMS_HEADER_LEN + (4U * i), &s_cache[i], sizeof(s_cache[i]));
        } else {
            s_cache[i] = g_paramDefs[i].defaultValue;
        }
    }
    s_unsaved = false;
    taskEXIT_CRITICAL();
}

void params_init(void) {
    load_from_flash();
}

bool param_get_u32(ParamId id, uint32_t *outValue) {
    if (id >= PARAM_COUNT) {
        return false;
    }
    *outValue = s_cache[id];
    return true;
}

/* Bounds the time with interrupts off. 10: the compass calibration's
   offset, soft-iron matrix and flag (#177). */
#define PARAM_SET_RANGE_MAX 12U

bool param_set_range(ParamId first, uint32_t const *values, uint16_t count) {
    if (count > PARAM_SET_RANGE_MAX || (uint32_t)first + count > PARAM_COUNT) {
        return false;
    }
    taskENTER_CRITICAL();
    bool const ok = !s_writing;
    if (ok) {
        for (uint16_t i = 0; i < count; i++) {
            if (s_cache[first + i] != values[i]) {
                s_cache[first + i] = values[i];
                s_unsaved = true;
            }
        }
    }
    taskEXIT_CRITICAL();
    return ok;
}

bool param_set_u32(ParamId id, uint32_t value) {
    return param_set_range(id, &value, 1U);
}

ParamResult param_save(void) {
    if (!write_begin()) {
        return PARAM_ERR_BUSY;
    }
    if (!s_unsaved) {
        s_writing = false;
        return PARAM_OK; /* nothing to write: spare the flash */
    }

    /* Whole record, every save (params.c's layout comment above). */
    uint8_t *const record = (uint8_t *)s_record;
    uint32_t const len = PARAMS_RECORD_LEN(PARAM_COUNT);
    record[0] = PARAMS_MAGIC;
    record[1] = PARAMS_VERSION;
    record[2] = (uint8_t)(PARAM_COUNT & 0xFFU);
    record[3] = (uint8_t)((uint32_t)PARAM_COUNT >> 8);
    record[len - 1U] = crc8_update(0U, record, len - 1U);

    bool const ok = params_backend_write(s_record, len);
    if (ok) {
        s_unsaved = false; /* no set ran meanwhile: s_writing refused it */
    }
    s_writing = false;
    return ok ? PARAM_OK : PARAM_ERR_FLASH_WRITE;
}

ParamResult param_revert(void) {
    if (!write_begin()) {
        return PARAM_ERR_BUSY;
    }
    load_from_flash();
    s_writing = false;
    return PARAM_OK;
}

bool param_unsaved(void) {
    return s_unsaved;
}

/* Walks a "0=SBUS,1=CRSF" choices string for `value` -- only the
   numbers before each '=' matter here, labels are for clients. */
static bool choice_listed(char const *choices, uint32_t value) {
    char const *p = choices;
    while (p != NULL && *p != '\0') {
        uint32_t v = 0U;
        bool digits = false;
        while (*p >= '0' && *p <= '9') {
            v = (v * 10U) + (uint32_t)(*p - '0');
            digits = true;
            p++;
        }
        if (digits && v == value) {
            return true;
        }
        p = strchr(p, ',');
        if (p != NULL) {
            p++;
        }
    }
    return false;
}

ParamResult param_value_allowed(ParamId id, uint32_t value) {
    if (id >= PARAM_COUNT) {
        return PARAM_ERR_UNKNOWN_PARAM;
    }
    ParamDef const *def = &g_paramDefs[id];
    switch ((ParamKind)def->kind) {
    case PARAM_KIND_NUMBER:
        if (def->type == PARAM_TYPE_I32) {
            return ((int32_t)value < (int32_t)def->min || (int32_t)value > (int32_t)def->max) ? PARAM_ERR_RANGE
                                                                                              : PARAM_OK;
        }
        return (value < def->min || value > def->max) ? PARAM_ERR_RANGE : PARAM_OK;
    case PARAM_KIND_BOOL:
        return value > 1U ? PARAM_ERR_BOOL : PARAM_OK;
    case PARAM_KIND_ENUM:
        return choice_listed(def->choices, value) ? PARAM_OK : PARAM_ERR_CHOICE;
    case PARAM_KIND_PORT:
        return PARAM_OK;
    }
    return PARAM_ERR_RANGE;
}

static ParamResult source_turn_on_check(ParamId sourceId, uint32_t value);

ParamResult param_set_checked(ParamId id, uint32_t value) {
    if (id >= PARAM_COUNT) {
        return PARAM_ERR_UNKNOWN_PARAM;
    }
    if (g_paramDefs[id].kind == PARAM_KIND_PORT) {
        return PARAM_ERR_FORMAT; /* needs a transport -- param_set_port() */
    }
    ParamResult const allowed = param_value_allowed(id, value);
    if (allowed != PARAM_OK) {
        return allowed;
    }
    if (param_id_is_output_field(id)) {
        return param_set_output(id, value);
    }
    ParamResult const claim = source_turn_on_check(id, value);
    if (claim != PARAM_OK) {
        return claim;
    }
    return param_set_u32(id, value) ? PARAM_OK : PARAM_ERR_BUSY;
}

/* One row per ParamResult (#69). `code` is part of the stable `cfg`
   interface (and a client's translation key); `text` is for the CLI. */
typedef struct {
    char const *code;
    char const *text;
    uint8_t status; /* ParamStatus */
} ParamResultInfo;

static ParamResultInfo const kResultInfo[PARAM_RESULT_COUNT] = {
    [PARAM_OK] = {"ok", "ok", PARAM_STATUS_OK},
    [PARAM_ERR_RANGE] = {"range", "out of range", PARAM_STATUS_REJECTED},
    [PARAM_ERR_ORDER] = {"order",
                         "would break min <= center <= max for this slot (move the limit on the far side first)",
                         PARAM_STATUS_REJECTED},
    [PARAM_ERR_BOOL] = {"bool", "must be 0 or 1", PARAM_STATUS_REJECTED},
    [PARAM_ERR_CHOICE] = {"choice", "not one of the allowed values", PARAM_STATUS_REJECTED},
    [PARAM_ERR_FORMAT] = {"format", "can't parse that value", PARAM_STATUS_REJECTED},
    [PARAM_ERR_PORT_MISSING] = {"port_missing", "no such port on this board", PARAM_STATUS_REJECTED},
    [PARAM_ERR_PORT_CLAIMED] = {"port_claimed", "port already claimed by another subsystem",
                                PARAM_STATUS_REJECTED},
    [PARAM_ERR_UNKNOWN_PARAM] = {"unknown_param", "no such param", PARAM_STATUS_NOT_FOUND},
    [PARAM_ERR_FLASH_WRITE] = {"flash_write", "flash write error, changes NOT saved", PARAM_STATUS_FAILED},
    [PARAM_ERR_BUSY] = {"busy", "a save is running, try again", PARAM_STATUS_FAILED},
};

static ParamResultInfo const *result_info(ParamResult result) {
    return (unsigned)result < PARAM_RESULT_COUNT ? &kResultInfo[result] : &kResultInfo[PARAM_ERR_FLASH_WRITE];
}

ParamStatus param_result_status(ParamResult result) {
    return (ParamStatus)result_info(result)->status;
}

char const *param_result_code(ParamResult result) {
    return result_info(result)->code;
}

char const *param_result_text(ParamResult result) {
    return result_info(result)->text;
}

char const *param_status_name(ParamStatus status) {
    switch (status) {
    case PARAM_STATUS_OK:
        return "ok";
    case PARAM_STATUS_REJECTED:
        return "rejected";
    case PARAM_STATUS_NOT_FOUND:
        return "not_found";
    case PARAM_STATUS_FAILED:
        return "failed";
    }
    return "failed";
}

int16_t param_find_by_name(char const *name) {
    for (uint16_t i = 0; i < PARAM_COUNT; i++) {
        if (strcmp(g_paramDefs[i].name, name) == 0) {
            return (int16_t)i;
        }
    }
    return -1;
}

ParamPortTransport param_port_transport(ParamId id) {
    return id == PARAM_MAG_PORT ? PARAM_PORT_TRANSPORT_I2C : PARAM_PORT_TRANSPORT_UART;
}

bool param_id_is_port_field(ParamId id) {
    return id == PARAM_GPS_PORT || id == PARAM_MAG_PORT || id == PARAM_INPUT_PORT ||
           id == PARAM_TELEMETRY_PORT;
}

/* Which ports this board has (#53, #54), from its HELM_HAS_PORT_<X>_UART
   and _I2C flags. Checked with defined() because a board only defines the
   flags for its own port letters. */

#if defined(HELM_HAS_PORT_A_UART) && HELM_HAS_PORT_A_UART
#define HELM_PORT_A_UART_BIT 1U
#else
#define HELM_PORT_A_UART_BIT 0U
#endif
#if defined(HELM_HAS_PORT_B_UART) && HELM_HAS_PORT_B_UART
#define HELM_PORT_B_UART_BIT 1U
#else
#define HELM_PORT_B_UART_BIT 0U
#endif
#if defined(HELM_HAS_PORT_C_UART) && HELM_HAS_PORT_C_UART
#define HELM_PORT_C_UART_BIT 1U
#else
#define HELM_PORT_C_UART_BIT 0U
#endif
#if defined(HELM_HAS_PORT_D_UART) && HELM_HAS_PORT_D_UART
#define HELM_PORT_D_UART_BIT 1U
#else
#define HELM_PORT_D_UART_BIT 0U
#endif
#if defined(HELM_HAS_PORT_E_UART) && HELM_HAS_PORT_E_UART
#define HELM_PORT_E_UART_BIT 1U
#else
#define HELM_PORT_E_UART_BIT 0U
#endif
#if defined(HELM_HAS_PORT_F_UART) && HELM_HAS_PORT_F_UART
#define HELM_PORT_F_UART_BIT 1U
#else
#define HELM_PORT_F_UART_BIT 0U
#endif
#if defined(HELM_HAS_PORT_G_UART) && HELM_HAS_PORT_G_UART
#define HELM_PORT_G_UART_BIT 1U
#else
#define HELM_PORT_G_UART_BIT 0U
#endif
#if defined(HELM_HAS_PORT_H_UART) && HELM_HAS_PORT_H_UART
#define HELM_PORT_H_UART_BIT 1U
#else
#define HELM_PORT_H_UART_BIT 0U
#endif
#if defined(HELM_HAS_PORT_I_UART) && HELM_HAS_PORT_I_UART
#define HELM_PORT_I_UART_BIT 1U
#else
#define HELM_PORT_I_UART_BIT 0U
#endif

#if defined(HELM_HAS_PORT_A_I2C) && HELM_HAS_PORT_A_I2C
#define HELM_PORT_A_I2C_BIT 1U
#else
#define HELM_PORT_A_I2C_BIT 0U
#endif
#if defined(HELM_HAS_PORT_B_I2C) && HELM_HAS_PORT_B_I2C
#define HELM_PORT_B_I2C_BIT 1U
#else
#define HELM_PORT_B_I2C_BIT 0U
#endif
#if defined(HELM_HAS_PORT_C_I2C) && HELM_HAS_PORT_C_I2C
#define HELM_PORT_C_I2C_BIT 1U
#else
#define HELM_PORT_C_I2C_BIT 0U
#endif
#if defined(HELM_HAS_PORT_D_I2C) && HELM_HAS_PORT_D_I2C
#define HELM_PORT_D_I2C_BIT 1U
#else
#define HELM_PORT_D_I2C_BIT 0U
#endif
#if defined(HELM_HAS_PORT_E_I2C) && HELM_HAS_PORT_E_I2C
#define HELM_PORT_E_I2C_BIT 1U
#else
#define HELM_PORT_E_I2C_BIT 0U
#endif
#if defined(HELM_HAS_PORT_F_I2C) && HELM_HAS_PORT_F_I2C
#define HELM_PORT_F_I2C_BIT 1U
#else
#define HELM_PORT_F_I2C_BIT 0U
#endif
#if defined(HELM_HAS_PORT_G_I2C) && HELM_HAS_PORT_G_I2C
#define HELM_PORT_G_I2C_BIT 1U
#else
#define HELM_PORT_G_I2C_BIT 0U
#endif
#if defined(HELM_HAS_PORT_H_I2C) && HELM_HAS_PORT_H_I2C
#define HELM_PORT_H_I2C_BIT 1U
#else
#define HELM_PORT_H_I2C_BIT 0U
#endif
#if defined(HELM_HAS_PORT_I_I2C) && HELM_HAS_PORT_I_I2C
#define HELM_PORT_I_I2C_BIT 1U
#else
#define HELM_PORT_I_I2C_BIT 0U
#endif

static uint8_t const kPortUartExists[HELM_PORT_LETTER_COUNT] = {
    HELM_PORT_A_UART_BIT, HELM_PORT_B_UART_BIT, HELM_PORT_C_UART_BIT, HELM_PORT_D_UART_BIT,
    HELM_PORT_E_UART_BIT, HELM_PORT_F_UART_BIT, HELM_PORT_G_UART_BIT, HELM_PORT_H_UART_BIT,
    HELM_PORT_I_UART_BIT,
};
static uint8_t const kPortI2cExists[HELM_PORT_LETTER_COUNT] = {
    HELM_PORT_A_I2C_BIT, HELM_PORT_B_I2C_BIT, HELM_PORT_C_I2C_BIT, HELM_PORT_D_I2C_BIT,
    HELM_PORT_E_I2C_BIT, HELM_PORT_F_I2C_BIT, HELM_PORT_G_I2C_BIT, HELM_PORT_H_I2C_BIT,
    HELM_PORT_I_I2C_BIT,
};

bool param_port_exists(uint8_t portIndex, ParamPortTransport transport) {
    if (portIndex >= HELM_PORT_LETTER_COUNT) {
        return false;
    }
    return (transport == PARAM_PORT_TRANSPORT_UART ? kPortUartExists[portIndex]
                                                    : kPortI2cExists[portIndex]) != 0U;
}

/* The subsystems that can claim a port. A new one needs a row here too. */
typedef struct {
    ParamId portId;
    ParamId sourceId;
} PortOwnerFields;

static PortOwnerFields const kPortOwners[] = {
    {PARAM_GPS_PORT, PARAM_GPS_SOURCE},
    {PARAM_MAG_PORT, PARAM_MAG_SOURCE},
    {PARAM_INPUT_PORT, PARAM_INPUT_SOURCE},
    {PARAM_TELEMETRY_PORT, PARAM_TELEMETRY_SOURCE},
};

/* Whether a subsystem other than `selfPortId`'s claims `port`: its
   `.source` is direct and its `.port` is this one. A subsystem that isn't
   direct claims nothing, whatever its `.port` says, and an unset port
   never collides. */
static bool port_claimed_by_other(ParamId selfPortId, uint32_t port) {
    if (port == PARAM_PORT_UNSET) {
        return false;
    }
    for (size_t i = 0; i < (sizeof(kPortOwners) / sizeof(kPortOwners[0])); i++) {
        if (kPortOwners[i].portId == selfPortId) {
            continue;
        }
        uint32_t otherSource = PARAM_PORT_SOURCE_NONE;
        uint32_t otherPort = PARAM_PORT_UNSET;
        param_get_u32(kPortOwners[i].sourceId, &otherSource);
        param_get_u32(kPortOwners[i].portId, &otherPort);
        if (otherSource == PARAM_PORT_SOURCE_DIRECT && otherPort == port) {
            return true;
        }
    }
    return false;
}

/* Turning a `.source` to direct claims the subsystem's `.port`, so it
   gets the same check as setting the port (#102): otherwise `gps.port = c`
   while gps.source is none, then another subsystem takes c, then
   `gps.source = direct` would leave two claims on c. OK for every other
   setting and value. */
static ParamResult source_turn_on_check(ParamId sourceId, uint32_t value) {
    if (value != PARAM_PORT_SOURCE_DIRECT) {
        return PARAM_OK;
    }
    for (size_t i = 0; i < (sizeof(kPortOwners) / sizeof(kPortOwners[0])); i++) {
        if (kPortOwners[i].sourceId == sourceId) {
            uint32_t port = PARAM_PORT_UNSET;
            param_get_u32(kPortOwners[i].portId, &port);
            return port_claimed_by_other(kPortOwners[i].portId, port) ? PARAM_ERR_PORT_CLAIMED : PARAM_OK;
        }
    }
    return PARAM_OK;
}

ParamResult param_set_port(ParamId portId, uint8_t portIndex, ParamPortTransport transport) {
    if (portIndex != PARAM_PORT_UNSET && !param_port_exists(portIndex, transport)) {
        return PARAM_ERR_PORT_MISSING;
    }
    if (port_claimed_by_other(portId, portIndex)) {
        return PARAM_ERR_PORT_CLAIMED;
    }
    return param_set_u32(portId, portIndex) ? PARAM_OK : PARAM_ERR_BUSY;
}

bool param_id_is_output_field(ParamId id) {
    return id >= PARAM_OUTPUT_SLOT_BASE && id <= PARAM_OUTPUT_SLOT_LAST;
}

ParamResult param_set_output(ParamId id, uint32_t value) {
    uint32_t const offset = (uint32_t)id - (uint32_t)PARAM_OUTPUT_SLOT_BASE;
    uint8_t const slot = (uint8_t)(offset / PARAM_OUTPUT_FIELD_COUNT);
    ParamOutputField const field = (ParamOutputField)(offset % PARAM_OUTPUT_FIELD_COUNT);

    if (field == PARAM_OUTPUT_FIELD_REVERSED) {
        if (value > 1U) {
            return PARAM_ERR_BOOL;
        }
    } else {
        if (value < PARAM_OUTPUT_PULSE_MIN_US || value > PARAM_OUTPUT_PULSE_MAX_US) {
            return PARAM_ERR_RANGE;
        }

        /* Order check against this slot's other two CURRENT values, with
           the candidate substituted in -- equal is fine (a slot pinned
           to one position is a legitimate, if odd, config). */
        uint32_t min = 0U;
        uint32_t center = 0U;
        uint32_t max = 0U;
        param_get_u32(param_output_slot_id(slot, PARAM_OUTPUT_FIELD_MIN), &min);
        param_get_u32(param_output_slot_id(slot, PARAM_OUTPUT_FIELD_CENTER), &center);
        param_get_u32(param_output_slot_id(slot, PARAM_OUTPUT_FIELD_MAX), &max);
        if (field == PARAM_OUTPUT_FIELD_MIN) {
            min = value;
        } else if (field == PARAM_OUTPUT_FIELD_CENTER) {
            center = value;
        } else {
            max = value;
        }
        if (min > center || center > max) {
            return PARAM_ERR_ORDER;
        }
    }

    return param_set_u32(id, value) ? PARAM_OK : PARAM_ERR_BUSY;
}
