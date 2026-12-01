#include "params.h"
#include "params_backend.h"

#include "board_features.h"

#include "FreeRTOS.h"
#include "task.h"

#include <stddef.h>
#include <string.h>

/* Registry -- one entry per ParamId (params.h). Positional: index i here
   is the i-th stored value in the flash record below, so
   entries must only ever be appended, never reordered (see params.h's
   own comment on PARAM_TEST_COUNTER).

   input_mode's default is deliberately this board's own compile-time
   HELM_RX_DEFAULT_PROTOCOL_SBUS/_CRSF (board_features.h), not a bare 0 --
   a never-written/freshly-erased record (params_init()'s "invalid,
   fall back to defaults" path) must still boot into the protocol this
   board's receiver is actually wired for (issue #10), not silently
   default to SBUS on a board wired for CRSF. Raw 0U/1U here, NOT
   lib/rx/rx.h's RX_INPUT_MODE_SBUS/_CRSF -- this file is built via
   add_params.py's own explicit BuildSources() call (see that script's
   comment), which never runs PlatformIO's LDF chain-scan over it, so it
   has no include path to lib/rx/ at all. Values must stay in sync with
   rx.h's own by hand; a board's HELM_RX_DEFAULT_PROTOCOL_* pick already
   works the same duplicated-by-hand way across board_features.h files. */
/* Issue #69 -- one macro per ParamKind, so every entry states its
   metadata in the same place as its name/default. Choice values mirror
   rx.h/servo.h/gps.h by hand, same "no include path from this file"
   reasoning as the defaults below. */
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
   every tick). The order check stays in param_set_output(). */
#define P_OUT_SLOT(N, center, rev)                                                                   \
    P_NUM("out" #N ".min", 1000U, PARAM_OUTPUT_PULSE_MIN_US, PARAM_OUTPUT_PULSE_MAX_US, PARAM_UNIT_US, 0U), \
    P_NUM("out" #N ".center", (center), PARAM_OUTPUT_PULSE_MIN_US, PARAM_OUTPUT_PULSE_MAX_US,         \
          PARAM_UNIT_US, 0U),                                                                        \
    P_NUM("out" #N ".max", 2000U, PARAM_OUTPUT_PULSE_MIN_US, PARAM_OUTPUT_PULSE_MAX_US, PARAM_UNIT_US, 0U), \
    P_BOOL("out" #N ".reversed", (rev), 0U)

#define P_FS_VALUE(N)                                                                                \
    P_NUM("out" #N ".fs_value", 1500U, PARAM_OUTPUT_PULSE_MIN_US, PARAM_OUTPUT_PULSE_MAX_US, PARAM_UNIT_US, 0U)

#define CHOICES_FS "0=hold,1=no pulses,2=value" /* PARAM_FS_* */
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
           PARAM_FLAG_REBOOT | PARAM_FLAG_HIDDEN), /* vestigial since #55, see params.h */
    /* servo_rate's default is 0 (SERVO_RATE_50HZ, lib/servo/servo.h) on
       every board -- unlike input_mode, this isn't a per-board hardware
       fact (no board_features.h flag drives it): 50Hz is simply the safe
       universal default that works with any servo, chosen once here for
       every target rather than duplicated per board_features.h. Raw 0U,
       not servo.h's SERVO_RATE_50HZ, for the same reason input_mode uses
       raw 0U/1U above -- no include path to lib/servo/ from this file. */
    P_ENUM("servo_rate", 0U, "0=50 Hz,1=250 Hz,3=333 Hz", PARAM_FLAG_REBOOT),

    /* Issue #54 -- gps/mag/input/telemetry's own .port/.protocol/.source
       triples (params.h's own comment on the PARAM_GPS_PORT block has
       the full rationale). PARAM_PORT_UNSET (0xFF), not 0 -- 0 is Port A,
       a real port, so it can't double as "no port claimed" the way
       out0.min etc. use a real 0 default elsewhere in this file.
       PARAM_PORT_SOURCE_NONE (0) is the real "not configured" value for
       .source, no clash there. .protocol defaults to plain 0 -- opaque,
       no meaning assigned by this store (params.h's own comment).

       mag stays fully inert here -- #54's original "no forced claim"
       default, unchanged. No driver reads it yet (#57's job). gps got
       its own real per-board defaults from #56 onward -- see that
       #if block below, same "duplicated by hand" convention as
       input/telemetry's own (further down this file). Defined this
       early (ahead of input/telemetry's own block) only because
       ParamId's fixed enum order (params.h) puts gps.*'s array entries
       first -- these macros just need to exist before their first use
       below, same as any other preprocessor definition. */
#if defined(STM32H7) /* matek_h743 -- the only board with a real GPS UART
                         transport today (HELM_HAS_GPS_UART_TRANSPORT,
                         board_features.h) */
#define HELM_GPS_DEFAULT_PORT 2U /* Port C, UART3 -- #40's original (and,
                                     until #56, only) GPS port; still the
                                     boot-identical default #56 itself
                                     requires. Port B (index 1) is the
                                     other real candidate -- #56's own
                                     "worth confirming gps.port b works"
                                     call-out, not this default. */
#define HELM_GPS_DEFAULT_SOURCE PARAM_PORT_SOURCE_DIRECT
#else /* afroflight32/nexus_xr -- no GPS UART transport implemented on
         either (board_features.h's own HELM_HAS_GPS_UART_TRANSPORT
         comment); afroflight32 also has nowhere free to bind one even
         if it did (its one real UART is already input's Port A, #55) */
#define HELM_GPS_DEFAULT_PORT PARAM_PORT_UNSET
#define HELM_GPS_DEFAULT_SOURCE PARAM_PORT_SOURCE_NONE
#endif

    P_PORT("gps.port", HELM_GPS_DEFAULT_PORT, PARAM_FLAG_REBOOT),
    P_ENUM("gps.protocol", 0U, "0=NMEA", PARAM_FLAG_REBOOT), /* GPS_PROTOCOL_NMEA (gps.h) --
                                              raw 0U here, no include path
                                              to lib/sensors/ from this
                                              file (same reasoning
                                              input_mode's own comment
                                              gives for lib/rx/) */
    P_ENUM("gps.source", HELM_GPS_DEFAULT_SOURCE, CHOICES_SOURCE, PARAM_FLAG_REBOOT),
    /* mag.*: hidden until #57 gives it a driver that reads them */
    P_PORT("mag.port", PARAM_PORT_UNSET, PARAM_FLAG_REBOOT | PARAM_FLAG_HIDDEN),
    P_NUM("mag.protocol", 0U, 0U, UINT32_MAX, PARAM_UNIT_NONE, PARAM_FLAG_REBOOT | PARAM_FLAG_HIDDEN),
    P_ENUM("mag.source", PARAM_PORT_SOURCE_NONE, CHOICES_SOURCE, PARAM_FLAG_REBOOT | PARAM_FLAG_HIDDEN),

    /* Issue #55 -- input/telemetry are the first real consumers of #54's
       shape, so unlike gps/mag above, these need real per-board defaults,
       not an inert PARAM_PORT_UNSET -- #55's own "boot-identical"
       requirement means a freshly-flashed/never-written board must still
       claim the exact port its receiver/telemetry link is actually wired
       to (.docs/hardware.md's port inventory, #52), same "don't silently
       default away from this board's real wiring" reasoning input_mode's
       own comment above already gives. Keyed off the STM32H7/STM32F1/
       STM32F7 chip-family macros lib/cli/cli.c already uses for board
       dispatch in a shared file -- this file has no include path to
       board.h's HELM_BOARD_NAME (same BuildSources() limitation this
       file's own top comment already explains for lib/rx/), so a
       preprocessor macro already available in every translation unit is
       the only board-identifying signal available here. One #define
       block per board, same "duplicated by hand" convention this file's
       own input_mode comment already documents for
       HELM_RX_DEFAULT_PROTOCOL_SBUS/_CRSF. */
#if defined(STM32H7) /* matek_h743 */
#define HELM_INPUT_DEFAULT_PORT 4U         /* Port E, UART6 -- SBUS today (#8) */
#define HELM_TELEMETRY_DEFAULT_PORT 5U     /* Port F, UART7 -- S.Port today (#18) */
#define HELM_TELEMETRY_DEFAULT_PROTOCOL 0U /* the only telemetry protocol implemented
                                               today (sport.c) -- no public enum yet,
                                               nothing branches on this value (#55's own
                                               scope: prove the mechanism against
                                               already-shipped wiring, not build real
                                               telemetry-protocol dispatch) */
#elif defined(STM32F1)                            /* afroflight32 */
#define HELM_INPUT_DEFAULT_PORT 0U                /* Port A, USART2 -- SBUS today (#52's audit) */
#define HELM_TELEMETRY_DEFAULT_PORT PARAM_PORT_UNSET /* no S.Port UART on this board
                                                          (HELM_HAS_SPORT_UART 0) */
#define HELM_TELEMETRY_DEFAULT_PROTOCOL 0U
#else /* nexus_xr (STM32F7) -- onboard ExpressLRS receiver (UART5, not a
         connector), ports.md's `source = onboard` case, not `direct` --
         .port stays unset, same as this board keeps every other
         HELM_HAS_* flag at 0: no bench-confirmed hardware to claim a
         real port index against yet. This file is excluded from
         nexus_xr's build entirely today anyway
         (HELM_FEATURE_PARAMS_PERSIST 0, board_features.h) -- this
         branch only matters once that changes. */
#define HELM_INPUT_DEFAULT_PORT PARAM_PORT_UNSET
#define HELM_TELEMETRY_DEFAULT_PORT PARAM_PORT_UNSET
#define HELM_TELEMETRY_DEFAULT_PROTOCOL 0U
#endif

#if defined(STM32F7) /* nexus_xr -- see the #define block above */
#define HELM_INPUT_DEFAULT_SOURCE PARAM_PORT_SOURCE_ONBOARD
#else /* matek_h743/afroflight32 -- both wired directly, no onboard/bridge case for RX today */
#define HELM_INPUT_DEFAULT_SOURCE PARAM_PORT_SOURCE_DIRECT
#endif

#if defined(STM32H7) /* matek_h743 -- the only board with a real S.Port UART today */
#define HELM_TELEMETRY_DEFAULT_SOURCE PARAM_PORT_SOURCE_DIRECT
#else
#define HELM_TELEMETRY_DEFAULT_SOURCE PARAM_PORT_SOURCE_NONE
#endif

    P_PORT("input.port", HELM_INPUT_DEFAULT_PORT, PARAM_FLAG_REBOOT),
    P_ENUM("input.protocol", HELM_RX_DEFAULT_PROTOCOL_CRSF ? 1U : 0U, CHOICES_INPUT_PROTOCOL, PARAM_FLAG_REBOOT), /* same
                                                        raw-0U/1U-not-rx.h's-enum reasoning
                                                        as input_mode's default above --
                                                        this is input_mode's real successor
                                                        as of #55 (see rx.c) */
    P_ENUM("input.source", HELM_INPUT_DEFAULT_SOURCE, CHOICES_SOURCE, PARAM_FLAG_REBOOT),
    P_PORT("telemetry.port", HELM_TELEMETRY_DEFAULT_PORT, PARAM_FLAG_REBOOT),
    P_ENUM("telemetry.protocol", HELM_TELEMETRY_DEFAULT_PROTOCOL, "0=S.Port", PARAM_FLAG_REBOOT),
    P_ENUM("telemetry.source", HELM_TELEMETRY_DEFAULT_SOURCE, CHOICES_SOURCE, PARAM_FLAG_REBOOT),

    /* Issue #39 -- output.c's per-slot endpoint/subtrim/reverse
       trim, HELM_PARAMS_MAX_OUTPUT_SLOTS (params.h) slots' worth
       regardless of board (see that file's own comment on why this
       isn't sized per-board). Defaults reproduce output.c's own
       pre-#39 hardcoded slotConfigs[] table exactly -- both real boards'
       tables agree on these same numbers for every slot (S3/OUT1 gets
       the asymmetric reversed 1000/1550/2000 subtrim, every other slot
       gets the plain symmetric 1000/1500/2000) -- so a first boot after
       #39 lands behaves identically to before it, no behavior change
       until someone actually calls `param set`. Raw 1000/1500/1550/2000
       here, not output.c's own OUTPUT_SERVO_MIN_US/_CENTER_US/_MAX_US --
       this file has no include path to output.c's private #defines
       (same "duplicated by hand, kept in sync manually" convention this
       file's own input_mode comment already documents for
       HELM_RX_DEFAULT_PROTOCOL_SBUS/_CRSF).
       Names are out<N>.min/center/max/reversed, N = output.c's own
       slotConfigs[] array index (0-based, NOT the physical silkscreen
       label -- see param_output_slot_id()'s own comment in params.h). */
    P_OUT_SLOT(0, 1550U, 1U),
    P_OUT_SLOT(1, 1500U, 0U),
    P_OUT_SLOT(2, 1500U, 0U),
    P_OUT_SLOT(3, 1500U, 0U),
    P_OUT_SLOT(4, 1500U, 0U),
    P_OUT_SLOT(5, 1500U, 0U),
    /* out6/out7: only meaningful on matek_h743 (HELM_SERVO_COUNT 8) --
       afroflight32 (HELM_SERVO_COUNT 6) never reads these, see
       HELM_PARAMS_MAX_OUTPUT_SLOTS's own comment in params.h. Still need
       real default values, even if unread there -- 0 would be a nonsense
       PWM pulse width, so these carry the same plain-slot default as
       every other non-S3/OUT1 slot, not a bare 0. */
    P_OUT_SLOT(6, 1500U, 0U),
    P_OUT_SLOT(7, 1500U, 0U),

    /* Issue #72 -- configurable mapping. Defaults reproduce the tables
       that used to be compiled into output.c/mapping.c, on both boards:
       slot 1 (S4/OUT2) is Pitch, every other slot passes through its
       same-numbered channel, Pitch mode/target read CH9/CH12. */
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
};

/* magic+version+CRC-validated record, same convention as
   aoa-boat-controller's *ConfigStore classes (params.h's own comment) --
   an invalid or never-written record falls back to every param's
   compiled default.

   Layout (version 8, issue #72), little-endian, byte offsets:
     [0] magic  [1] version  [2..3] count (u16)
     [4 .. 4+4*count)  values, positional by ParamId
     [4+4*count]       CRC-8 over every byte before it
   Storing `count` makes appending a param a non-event: a record with
   fewer values than this firmware's PARAM_COUNT keeps every saved value
   and fills the new params with their defaults; one with more (written
   by newer firmware) keeps the first PARAM_COUNT. Bump PARAMS_VERSION
   only when an EXISTING param's meaning changes -- not to add one.

   History: versions 1-5 grew the record as params were added and threw
   saved settings away each time (#10, #31, #39, #54); 6 and 7 changed the
   meaning of the port defaults (#55, #56 -- a stale record had kept
   `input.port` unset and masked the collision check). Version 7's layout
   is version 8's with a fixed count of 47 (bytes 2..3 were zeroed
   padding), so a version-7 record is migrated, not discarded: the
   settings saved before #72 survive the upgrade. */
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

/* Two tasks can write (CLI, S.Port). A write that starts during another is
   refused: it would change the record while it's being programmed. */
static bool s_writing;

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

static void load_defaults(void) {
    for (uint16_t i = 0; i < PARAM_COUNT; i++) {
        s_cache[i] = g_paramDefs[i].defaultValue;
    }
}

void params_init(void) {
    /* Start from defaults: params the saved record doesn't have (added
       since it was written) keep them. */
    load_defaults();

    uint8_t header[PARAMS_HEADER_LEN];
    params_backend_read(0, header, sizeof(header));
    if (header[0] != PARAMS_MAGIC) {
        return; /* also the honest outcome on a never-written/erased region */
    }

    uint32_t count;
    if (header[1] == PARAMS_VERSION) {
        count = (uint32_t)header[2] | ((uint32_t)header[3] << 8);
    } else if (header[1] == 7U) {
        count = PARAMS_V7_COUNT;
    } else {
        return; /* older layouts, or a meaning change: defaults */
    }
    if (PARAMS_RECORD_LEN(count) > PARAMS_REGION_SIZE) {
        return;
    }

    uint8_t crc = crc8_update(0U, header, sizeof(header));
    for (uint32_t i = 0; i < count; i++) {
        uint32_t value;
        params_backend_read(PARAMS_HEADER_LEN + (4U * i), &value, sizeof(value));
        crc = crc8_update(crc, (uint8_t const *)&value, sizeof(value));
        if (i < PARAM_COUNT) {
            s_cache[i] = value;
        }
    }
    uint8_t storedCrc;
    params_backend_read(PARAMS_RECORD_LEN(count) - 1U, &storedCrc, 1U);
    if (storedCrc != crc) {
        load_defaults(); /* corrupt: drop whatever was copied in */
    }
}

bool param_get_u32(ParamId id, uint32_t *outValue) {
    if (id >= PARAM_COUNT) {
        return false;
    }
    *outValue = s_cache[id];
    return true;
}

static void swap_values(ParamId first, uint32_t *values, uint16_t count) {
    for (uint16_t i = 0; i < count; i++) {
        uint32_t const previous = s_cache[first + i];
        s_cache[first + i] = values[i];
        values[i] = previous;
    }
}

#define PARAM_SET_RANGE_MAX 8U

bool param_set_range(ParamId first, uint32_t const *values, uint16_t count) {
    uint32_t swap[PARAM_SET_RANGE_MAX];
    if (count > PARAM_SET_RANGE_MAX || (uint32_t)first + count > PARAM_COUNT) {
        return false;
    }
    if (!write_begin()) {
        return false;
    }
    memcpy(swap, values, count * sizeof(swap[0]));
    swap_values(first, swap, count);

    /* Whole record, every write (params.c's layout comment above). */
    uint8_t *const record = (uint8_t *)s_record;
    uint32_t const len = PARAMS_RECORD_LEN(PARAM_COUNT);
    record[0] = PARAMS_MAGIC;
    record[1] = PARAMS_VERSION;
    record[2] = (uint8_t)(PARAM_COUNT & 0xFFU);
    record[3] = (uint8_t)((uint32_t)PARAM_COUNT >> 8);
    record[len - 1U] = crc8_update(0U, record, len - 1U);

    bool const ok = params_backend_write(s_record, len);
    if (!ok) {
        /* Roll the cache back -- a failed flash write must not leave the
           in-RAM value claiming success (params_backend_write()'s own
           comment: this is the exact failure mode issue #32 exists to
           close off). */
        swap_values(first, swap, count);
    }
    s_writing = false;
    return ok;
}

bool param_set_u32(ParamId id, uint32_t value) {
    return param_set_range(id, &value, 1U);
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
    return param_set_u32(id, value) ? PARAM_OK : PARAM_ERR_FLASH_WRITE;
}

/* Issue #69 -- one row per ParamResult, indexed by its value. `code` is
   part of the stable `cfg` interface (and a client's i18n key); `text`
   is for the human CLI only. */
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
    [PARAM_ERR_FLASH_WRITE] = {"flash_write", "flash write error, value NOT saved", PARAM_STATUS_FAILED},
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

bool param_id_is_port_field(ParamId id) {
    return id == PARAM_GPS_PORT || id == PARAM_MAG_PORT || id == PARAM_INPUT_PORT ||
           id == PARAM_TELEMETRY_PORT;
}

/* Port-existence lookup (issue #54, validating against #53's per-board
   HELM_HAS_PORT_<X>_UART/_I2C flags). Guarded per letter with #ifdef,
   not a bare HELM_HAS_PORT_<X>_UART reference -- a board only ever
   #defines the flag for port letters its own inventory
   (.docs/hardware.md) actually names; afroflight32, for example, never
   defines HELM_HAS_PORT_C_UART at all (it only has Ports A/B), so
   referencing it directly would fail to compile there. An undefined
   flag here is treated identically to one #defined 0 -- both mean
   "this board doesn't have this port letter/transport". 9 letters
   (A-I) -- the largest port-letter span any of the three current
   boards uses (matek_h743's I) -- bump if a future board ever needs
   more. HELM_PORT_LETTER_COUNT itself lives in params.h (#69: the CLI
   walks it to report this board's ports). */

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

/* The one place this otherwise subsystem-agnostic store knows the 4
   real subsystems' names -- same kind of necessary exception g_paramDefs
   itself already is. Whichever subsystem is added next (a future bridge,
   ports.md's "Telemetry bridges" section) gets a row here too, same as
   it gets rows in g_paramDefs above. */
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

ParamResult param_set_port(ParamId portId, uint8_t portIndex, ParamPortTransport transport) {
    if (portIndex != PARAM_PORT_UNSET && !param_port_exists(portIndex, transport)) {
        return PARAM_ERR_PORT_MISSING;
    }

    /* Collision check -- a port claimed (`.source == DIRECT`) by a
       DIFFERENT subsystem already pointing its own `.port` at the same
       letter is rejected, full stop (ports.md's port-collision rule).
       A subsystem whose `.source != DIRECT` doesn't count as claiming
       anything, regardless of whatever its `.port` currently holds --
       `.port`/`.protocol` are only meaningful when `.source == DIRECT`
       (params.h's own comment), so a stale/default `.port` value on an
       onboard- or none-sourced subsystem must never block someone else
       from taking that letter. PARAM_PORT_UNSET itself never collides
       with anything, real or not -- skip the check entirely when
       clearing a claim. */
    if (portIndex != PARAM_PORT_UNSET) {
        for (size_t i = 0; i < (sizeof(kPortOwners) / sizeof(kPortOwners[0])); i++) {
            if (kPortOwners[i].portId == portId) {
                continue; /* self */
            }

            uint32_t otherSource = PARAM_PORT_SOURCE_NONE;
            uint32_t otherPort = PARAM_PORT_UNSET;
            param_get_u32(kPortOwners[i].sourceId, &otherSource);
            param_get_u32(kPortOwners[i].portId, &otherPort);

            if (otherSource == PARAM_PORT_SOURCE_DIRECT && otherPort == (uint32_t)portIndex) {
                return PARAM_ERR_PORT_CLAIMED;
            }
        }
    }

    return param_set_u32(portId, portIndex) ? PARAM_OK : PARAM_ERR_FLASH_WRITE;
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

    return param_set_u32(id, value) ? PARAM_OK : PARAM_ERR_FLASH_WRITE;
}
