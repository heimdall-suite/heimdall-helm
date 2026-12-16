#ifndef HELM_PARAMS_H
#define HELM_PARAMS_H

#include <stdbool.h>
#include <stdint.h>

/* Settings kept in flash (#32): get, set and list over a fixed registry
   (g_paramDefs, params.c). The flash access is per chip, chosen with
   custom_helm_params_backend (stm32h7.c, stm32f1.c; params_backend.h).
   Built only with HELM_FEATURE_PARAMS_PERSIST. */

/* Output settings exist for this many slots on every board: the most
   any board has (matek_h743). The registry needs fixed names
   ("out1.min"...), so the list can't follow each board's
   HELM_SERVO_COUNT. afroflight32 (6 outputs) carries two unused slots. */
#define HELM_PARAMS_MAX_OUTPUT_SLOTS 8

/* The four settings of one output slot, in their stored order. Don't
   reorder (see ParamId). */
typedef enum {
    PARAM_OUTPUT_FIELD_MIN = 0,
    PARAM_OUTPUT_FIELD_CENTER,
    PARAM_OUTPUT_FIELD_MAX,
    PARAM_OUTPUT_FIELD_REVERSED,
    PARAM_OUTPUT_FIELD_COUNT,
} ParamOutputField;

/* One id per setting. Flash holds the values by position, so only
   append: never reorder, remove or reuse an id, or an old record would be
   read into the wrong setting. */
typedef enum {
    PARAM_TEST_COUNTER = 0, /* hidden, unused: the store's first test value */
    PARAM_INPUT_MODE,       /* hidden, unused since input.protocol (#55) */
    PARAM_SERVO_RATE,       /* servo frame rate (#31), SERVO_RATE_* (servo.h). One
   for all outputs: the period belongs to the timer, which
   several outputs share. */

    /* .port, .protocol and .source per subsystem (#54,
       .docs/architecture/ports.md). .protocol means whatever the reader
       decides; this store doesn't check it.

       gps is read by gps.c (#56), mag by mag.c (#57), input.port and
       input.source by crsf.c (#9) and sbus.c, telemetry.port and
       telemetry.source by sport.c (#103). */
    PARAM_GPS_PORT,
    PARAM_GPS_PROTOCOL,
    PARAM_GPS_SOURCE,
    PARAM_MAG_PORT,
    PARAM_MAG_PROTOCOL,
    PARAM_MAG_SOURCE,
    PARAM_INPUT_PORT,
    PARAM_INPUT_PROTOCOL,
    PARAM_INPUT_SOURCE,
    PARAM_TELEMETRY_PORT,
    PARAM_TELEMETRY_PROTOCOL,
    PARAM_TELEMETRY_SOURCE,

    /* out<N>.min/center/max/reversed (#39), slot by slot. Use
       param_output_slot_id(). */
    PARAM_OUTPUT_SLOT_BASE,
    PARAM_OUTPUT_SLOT_LAST = PARAM_OUTPUT_SLOT_BASE + (HELM_PARAMS_MAX_OUTPUT_SLOTS * PARAM_OUTPUT_FIELD_COUNT) - 1,

    /* Routing (#72): out<N>.src for every slot (PARAM_SRC_*,
       param_output_src_id()), then each function input's channel (PARAM_CH_*).
       Reboot-only: re-routing an output while running could jerk a servo. */
    PARAM_OUTPUT_SRC_BASE,
    PARAM_PITCH_MODE_CH = PARAM_OUTPUT_SRC_BASE + HELM_PARAMS_MAX_OUTPUT_SLOTS,
    PARAM_PITCH_TARGET_CH,

    /* Failsafe per output (#66): out<N>.fs (PARAM_FS_*), then out<N>.fs_value
       (us). Applied live. A throttle must be VALUE at idle: a servo without
       pulses stays where it is. */
    PARAM_OUTPUT_FS_BASE,
    PARAM_OUTPUT_FS_VALUE_BASE = PARAM_OUTPUT_FS_BASE + HELM_PARAMS_MAX_OUTPUT_SLOTS,
    PARAM_OUTPUT_FS_VALUE_LAST = PARAM_OUTPUT_FS_VALUE_BASE + HELM_PARAMS_MAX_OUTPUT_SLOTS - 1,

    /* IMU mounting and calibration (#75), read at boot. Gyro bias in m deg/s
       in the chip's axes, level in 1/100 deg. `imu calibrate` writes all but
       the first, in this order, in one flash write. */
    PARAM_IMU_MOUNT,
    PARAM_IMU_GYRO_X,
    PARAM_IMU_GYRO_Y,
    PARAM_IMU_GYRO_Z,
    PARAM_IMU_LEVEL_PITCH,
    PARAM_IMU_LEVEL_ROLL,
    PARAM_IMU_CALIBRATED,

    /* Which of the board's voltage inputs is "the battery" in telemetry:
       an index into HELM_BATTERY_VOLTAGE_NAMES (board_features.h). Live. */
    PARAM_BATTERY_INPUT,

    /* Attitude estimator (#49), applied live. att.tau: how slowly the
       accelerometer corrects the gyro. att.lowpass: on the accelerometer
       and the yaw rate the turn gate reads. The gates: the accelerometer
       counts fully while |accel| is within att.accel.full of 1 g and the
       yaw rate below att.turn.full, not at all from att.accel.zero and
       att.turn.zero, linearly between; the two are multiplied. */
    PARAM_ATT_TAU,
    PARAM_ATT_LOWPASS,
    PARAM_ATT_ACCEL_FULL,
    PARAM_ATT_ACCEL_ZERO,
    PARAM_ATT_TURN_FULL,
    PARAM_ATT_TURN_ZERO,

    /* Log function's record input (#43, lib/mapping): the channel whose
       switch turns logging on (above the middle of its upper half) and
       off, PARAM_CH_*. Reboot-only, as every function input. */
    PARAM_LOG_RECORD_CH,

    /* Accelerometer offset (#173), mg in the chip's axes, X then Y: taken
       off every sample before the axis rotation. `imu accel` measures it,
       in one flash write. Z isn't measured: it moves a tilt by under
       0.1 deg per 50 mg. */
    PARAM_IMU_ACC_X,
    PARAM_IMU_ACC_Y,

    /* External compass (#177). mag.mount: how the module is turned in
       the hull, as imu.mount. From `mag calibrate`, in the chip's axes:
       offset (nT, hard iron) and the soft-iron matrix (per mille,
       symmetric: scale.* its diagonal, soft.* the rest), corrected =
       soft * (raw - offset). Kept together, in this order: finish sets
       them in one go. Live: the compass task reads them every second. */
    PARAM_MAG_MOUNT,
    PARAM_MAG_OFF_X,
    PARAM_MAG_OFF_Y,
    PARAM_MAG_OFF_Z,
    PARAM_MAG_SCALE_X,
    PARAM_MAG_SCALE_Y,
    PARAM_MAG_SCALE_Z,
    PARAM_MAG_SOFT_XY,
    PARAM_MAG_SOFT_XZ,
    PARAM_MAG_SOFT_YZ,
    PARAM_MAG_CALIBRATED,

    PARAM_COUNT,
} ParamId;

/* out<N>.src values (#72). Channels and functions have separate ranges,
   so adding one never renumbers the other: append functions after
   PARAM_SRC_PITCH. params.c's choices string repeats them by hand. */
#define PARAM_SRC_OFF 0U            /* no pulses on this output */
#define PARAM_SRC_CHANNEL_FIRST 1U  /* 1..16 = passthrough CH1..CH16 */
#define PARAM_SRC_CHANNEL_LAST 16U
#define PARAM_SRC_FUNCTION_BASE 32U
#define PARAM_SRC_PITCH 32U
#define PARAM_SRC_TEST 33U /* bench-only (#79); value stays reserved in every build */

/* Function-input channel params (`pitch.mode.ch`, ...): 1..16 = CH1..CH16,
   0 = not assigned. Pitch without a mode channel runs OFF; without a
   target channel its output's failsafe applies (#99). */
#define PARAM_CH_NONE 0U

static inline ParamId param_output_src_id(uint8_t slot) {
    return (ParamId)(PARAM_OUTPUT_SRC_BASE + (uint32_t)slot);
}

/* `out<N>.fs` values (#66). */
#define PARAM_FS_HOLD 0U
#define PARAM_FS_NO_PULSE 1U
#define PARAM_FS_VALUE 2U

static inline ParamId param_output_fs_id(uint8_t slot) {
    return (ParamId)(PARAM_OUTPUT_FS_BASE + (uint32_t)slot);
}

static inline ParamId param_output_fs_value_id(uint8_t slot) {
    return (ParamId)(PARAM_OUTPUT_FS_VALUE_BASE + (uint32_t)slot);
}

/* Whether a .port needs a UART or I2C on that letter (#53). The caller
   says which: only the subsystem knows what its protocol runs on. */
typedef enum {
    PARAM_PORT_TRANSPORT_UART = 0,
    PARAM_PORT_TRANSPORT_I2C,
} ParamPortTransport;

/* .source values (ports.md, "Onboard fact vs. runtime choice"). Higher
   values are reserved for bridges. Whether ONBOARD exists on this board
   isn't checked here. */
typedef enum {
    PARAM_PORT_SOURCE_NONE = 0,   /* not configured, no active source */
    PARAM_PORT_SOURCE_DIRECT,     /* uses this subsystem's own .port + .protocol */
    PARAM_PORT_SOURCE_ONBOARD,    /* the board's own chip (HELM_HAS_MAG etc.) */
} ParamPortSource;

/* .port when the subsystem claims no port. Ports are stored as 0-based
   letter indices (A=0); the CLI shows the letter. */
#define PARAM_PORT_UNSET 0xFFU

/* The id of one output setting. `slot` is the index into output.c's
   slot table, not the silkscreen label (S3, OUT1...), which differs per
   board. Must be below HELM_PARAMS_MAX_OUTPUT_SLOTS. */
static inline ParamId param_output_slot_id(uint8_t slot, ParamOutputField field) {
    return (ParamId)(PARAM_OUTPUT_SLOT_BASE + ((uint32_t)slot * PARAM_OUTPUT_FIELD_COUNT) + (uint32_t)field);
}

typedef enum {
    PARAM_TYPE_U32,
    PARAM_TYPE_I32, /* stored, min and max as two's complement (#75) */
} ParamType;

/* Metadata per setting (#69), so a client (the web configurator, `cfg
   params`) can show and pre-check it without knowing it. The firmware
   still decides: param_value_allowed() checks every write. */
typedef enum {
    PARAM_KIND_NUMBER = 0, /* plain u32, limited to [min, max] */
    PARAM_KIND_BOOL,       /* 0/1 */
    PARAM_KIND_ENUM,       /* one of `choices` */
    PARAM_KIND_PORT,       /* a port letter or none -- validated by
                              param_set_port(), not min/max */
} ParamKind;

typedef enum {
    PARAM_UNIT_NONE = 0,
    PARAM_UNIT_US,
    PARAM_UNIT_MDPS, /* m deg/s */
    PARAM_UNIT_CDEG, /* 1/100 deg */
    PARAM_UNIT_MS,
    PARAM_UNIT_HZ,
    PARAM_UNIT_MG,  /* 1/1000 g */
    PARAM_UNIT_DPS, /* deg/s */
    PARAM_UNIT_NT,  /* nanotesla */
    PARAM_UNIT_PERMILLE,
} ParamUnit;

/* Read once at start, so a change needs a reboot. Clear: applied live. */
#define PARAM_FLAG_REBOOT 0x01U
/* Unused or test-only. Still settable, but a client hides it by default. */
#define PARAM_FLAG_HIDDEN 0x02U
/* Not settable from the radio (#76): the radio's own link depends on it,
   so a wrong value would cut off the link needed to fix it. The CLI and
   the configurator can still set it. A new setting is writable from the
   radio unless it joins this short list. */
#define PARAM_FLAG_NO_RADIO 0x04U

typedef struct {
    const char *name;
    ParamType type;
    uint32_t defaultValue;
    uint32_t min;        /* PARAM_KIND_NUMBER only */
    uint32_t max;        /* PARAM_KIND_NUMBER only */
    const char *choices; /* PARAM_KIND_ENUM only: "0=SBUS,1=CRSF" -- value=label
                            pairs, comma-separated, labels free of ',' '=' '"' */
    uint8_t kind;        /* ParamKind */
    uint8_t unit;        /* ParamUnit */
    uint8_t flags;       /* PARAM_FLAG_* */
} ParamDef;

/* One entry per ParamId, in params.c. */
extern ParamDef const g_paramDefs[PARAM_COUNT];

/* The result of every write or check (#69), the same on every transport
   (CLI, `cfg`, S.Port push, CRSF later). Two levels, like an HTTP status
   and a problem code:
   - param_result_status(): the class a client can handle generically
   - param_result_code(): the specific reason as a short stable string
     ("range"), also the client's translation key
   Append only, like ParamId: a binary transport sends the number. */
typedef enum {
    PARAM_OK = 0,
    PARAM_ERR_RANGE = 1,         /* NUMBER outside [min, max] */
    PARAM_ERR_ORDER = 2,         /* out<N>.*: would break min <= center <= max */
    PARAM_ERR_BOOL = 3,          /* BOOL not 0/1 */
    PARAM_ERR_CHOICE = 4,        /* ENUM not one of `choices` */
    PARAM_ERR_FORMAT = 5,        /* unparseable value text (transport-side parse) */
    PARAM_ERR_PORT_MISSING = 6,  /* no such port letter/transport on this board */
    PARAM_ERR_PORT_CLAIMED = 7,  /* port already claimed by another subsystem */
    PARAM_ERR_UNKNOWN_PARAM = 8, /* no param by that name/id */
    PARAM_ERR_FLASH_WRITE = 9,   /* param_save(): the flash write failed; changes stay unsaved */
    PARAM_ERR_BUSY = 10,         /* a save or revert is running; try again (#149) */
    PARAM_RESULT_COUNT
} ParamResult;

typedef enum {
    PARAM_STATUS_OK = 0,
    PARAM_STATUS_REJECTED,  /* the request was understood, the value isn't allowed */
    PARAM_STATUS_NOT_FOUND, /* no such param (client/firmware version mismatch?) */
    PARAM_STATUS_FAILED,    /* the board couldn't do it -- nothing changed */
} ParamStatus;

ParamStatus param_result_status(ParamResult result);
/* "ok", "range", "order", ... -- stable, part of the `cfg` interface. */
char const *param_result_code(ParamResult result);
/* "ok" / "rejected" / "not_found" / "failed" */
char const *param_status_name(ParamStatus status);
/* English explanation for the CLI. `cfg` sends the code and lets the
   client translate. */
char const *param_result_text(ParamResult result);

/* Checks `value` against the setting's metadata: RANGE, BOOL or CHOICE.
   Always OK for a port (param_set_port() checks those) and without the
   output order check (param_set_output()). */
ParamResult param_value_allowed(ParamId id, uint32_t value);

/* Checked write for every setting but ports: metadata, then for
   out<N>.* the order check, and for a `.source` turned to direct the same
   port collision check as param_set_port() (#102), then the value in RAM.
   Nothing changes unless the result is OK. A port gives PARAM_ERR_FORMAT:
   use param_set_port(). */
ParamResult param_set_checked(ParamId id, uint32_t value);

/* Reads the record from flash into RAM; call once, before any get or set.
   A missing or invalid record (magic, version or CRC) gives every setting
   its default: all or nothing, as aoa-boat-controller did. */
void params_init(void);

/* False, and *outValue unchanged, for an unknown id. */
bool param_get_u32(ParamId id, uint32_t *outValue);

/* Set then save (#149, .docs/architecture/radio-config.md): a set changes
   RAM only, and live settings take effect at once. One set of pending
   changes for the whole board, whoever made them (CLI, `cfg`, a radio):
   param_save() writes them all, param_revert() drops them all. A reboot
   without a save drops them too. */

/* Sets several consecutive params in RAM, all or none (#75). Values
   aren't checked: for a caller that has just measured them. False for an
   unknown or too long range, or while a save or revert runs. */
bool param_set_range(ParamId first, uint32_t const *values, uint16_t count);

/* Sets one value in RAM. Unchecked: use param_set_checked() for values
   from outside. False for an unknown id, or while a save or revert runs
   (PARAM_ERR_BUSY to a checked caller). */
bool param_set_u32(ParamId id, uint32_t value);

/* Writes every value to flash as one record. OK without a write when
   nothing is unsaved. PARAM_ERR_FLASH_WRITE if the write failed: RAM keeps
   the changes, still unsaved, and the previous record may be gone (#96).
   PARAM_ERR_BUSY if another save or revert runs. Blocks: on matek_h743 it
   erases a 128 KB sector and takes about a second (#97). */
ParamResult param_save(void);

/* Reads the saved record back into RAM, dropping every unsaved change.
   Live settings follow at their next read; reboot-only ones were never
   applied. PARAM_ERR_BUSY if a save runs. */
ParamResult param_revert(void);

/* True when RAM holds a change that param_save() hasn't written: set by
   a set that changed a value, cleared by a save or revert. One flag; no
   list of what changed. */
bool param_unsaved(void);

/* The id of the setting with this exact name, or -1. */
int16_t param_find_by_name(char const *name);

/* True for the four .port settings: the CLI shows those as letters. */
bool param_id_is_port_field(ParamId id);

/* Which transport a .port setting needs: mag.port is I2C (matek_h743's
   port H, afroflight32's port B), the rest are UARTs. */
ParamPortTransport param_port_transport(ParamId id);

/* Whether port `portIndex` (A=0) exists on this board for `transport`:
   HELM_HAS_PORT_<X>_UART/_I2C (#53). A flag the board doesn't define
   counts as 0. */
bool param_port_exists(uint8_t portIndex, ParamPortTransport transport);

/* Sets one of the four .port settings, after two checks (#54): the port
   exists for `transport`, and no other subsystem has it with .source
   DIRECT. PARAM_ERR_PORT_MISSING or _CLAIMED (nothing written), or
   _FLASH_WRITE. */
ParamResult param_set_port(ParamId portId, uint8_t portIndex, ParamPortTransport transport);

/* Absolute pulse limits for out<N>.min/center/max (#65): the electrical
   range of the servos on these boats (AGFRC B24CLM, 500-2500 us up to
   333 Hz; standard Futaba sits inside it, Futaba SR/UR mode doesn't and
   isn't supported). 2500 stays below the shortest frame (333 Hz, 3000 us),
   so a pulse never fills a frame. These protect the electronics; each
   slot's own min/max protects the linkage. */
#define PARAM_OUTPUT_PULSE_MIN_US 500U
#define PARAM_OUTPUT_PULSE_MAX_US 2500U

/* Port letters A-I: the most any board has. */
#define HELM_PORT_LETTER_COUNT 9U


/* True if `id` is one of the out<N>.min/center/max/reversed params. */
bool param_id_is_output_field(ParamId id);

/* Checked write for out<N>.*: the absolute limits, min <= center <= max
   against the slot's other two values, and reversed 0 or 1. Every
   transport goes through it (CLI, S.Port push). Nothing is written unless
   the result is OK. Moving a whole range past its old values needs the
   right order (raise max before center). */
ParamResult param_set_output(ParamId id, uint32_t value);

#endif /* HELM_PARAMS_H */
