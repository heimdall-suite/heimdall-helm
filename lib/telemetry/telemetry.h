#ifndef HELM_TELEMETRY_H
#define HELM_TELEMETRY_H

#include <stdint.h>

/* Telemetry table (#16): named values, kept fresh by a gather task that
   reads each source's latest value. Protocol adapters (S.Port #18, CRSF
   #19) only read this table, never a sensor directly. Link quality isn't
   here: the receiver reports it itself
   (.docs/architecture/telemetry.md). */

typedef enum {
    TELEM_STATUS_OK,
    TELEM_STATUS_STALE,  /* the source's own STALE: its last reading, kept a
                            little past its period. */
    TELEM_STATUS_FAILED, /* source reported FAILED/absent, or the value
                            wasn't refreshed for TELEMETRY_MAX_AGE_MS (#100). */
} TelemetryStatus;

typedef enum {
    /* Heartbeat: uptime in seconds (#17). */
    TELEM_FIELD_TEST,

    /* Baro (#33). FAILED without a baro or when its read fails. */
    TELEM_FIELD_BARO_PRESSURE,    /* station pressure, Pa */
    TELEM_FIELD_BARO_TEMPERATURE, /* chip's own die temperature, deg C */

    /* Battery (#24, #41). */
    TELEM_FIELD_BATTERY_VOLTAGE, /* pack voltage, volts */
    TELEM_FIELD_BATTERY_CURRENT, /* pack current, amps */

    /* GPS (#40, #41). FAILED without a fix, or when the module is silent. */
    TELEM_FIELD_GPS_LATITUDE,   /* decimal degrees, +N/-S */
    TELEM_FIELD_GPS_LONGITUDE,  /* decimal degrees, +E/-W */
    TELEM_FIELD_GPS_ALTITUDE,   /* MSL altitude, meters */
    TELEM_FIELD_GPS_SPEED,      /* ground speed, m/s */
    TELEM_FIELD_GPS_COURSE,     /* course over ground, degrees true */
    TELEM_FIELD_GPS_SATELLITES, /* OK whenever GPS is talking, fix or not */
    /* UTC from the GPS, as plain numbers a float holds exactly: yymmdd
       and hhmmss. OK while the GPS has a valid time. */
    TELEM_FIELD_GPS_DATE,
    TELEM_FIELD_GPS_TIME,

    /* Pitch mode and target from the mapping stage, for the radio's
       aoa-boat-controller-compatible 0x5101 value (#63). */
    TELEM_FIELD_PITCH_MODE,   /* PitchMode as a number: 0=OFF/1=LIMIT/2=ACTIVE */
    TELEM_FIELD_PITCH_TARGET, /* degrees for LIMIT/ACTIVE, percent of slider travel
                                  for OFF -- display units only, see telemetry.c's
                                  TELEMETRY_AOA_TARGET_MAX_DEG */
    /* The attitude estimator (#49), degrees. OK while it has settled values,
       calibrated or not; FAILED otherwise, or without the estimator. */
    TELEM_FIELD_ATTITUDE_PITCH, /* bow up positive */
    TELEM_FIELD_ATTITUDE_ROLL,  /* right side down positive */

    /* Percent of the time the CPU was awake, not asleep in the idle hook,
       over the last second. FAILED on boards without run-time stats. */
    TELEM_FIELD_SYS_AWAKE,

    /* The blackbox (#43), set by its own task once a second. FAILED on
       boards without one. */
    TELEM_FIELD_LOG_STATE,      /* TelemetryLogState */
    TELEM_FIELD_LOG_FLASH_USED, /* percent of the log flash in use, whole */

    /* The compass (#177, #182): heading in degrees magnetic, 0 to under
       360, from the module alone, to whole hundredths. FAILED without a
       compass, or until it is calibrated: never a made-up heading. */
    TELEM_FIELD_MAG_HEADING,

    TELEM_FIELD_COUNT,
} TelemetryField;

/* TELEM_FIELD_LOG_STATE's values. */
typedef enum {
    TELEM_LOG_OFF,       /* not logging: never started, or stopped */
    TELEM_LOG_RECORDING,
    TELEM_LOG_FAULT,     /* stopped by itself: flash full, or a write failed */
} TelemetryLogState;

typedef struct {
    float value;
    TelemetryStatus status;
    uint32_t last_updated_ms;
} TelemetryEntry;

/* A value not refreshed for this long reads FAILED (#100), so a stalled
   gather task can't keep a frozen battery voltage looking fresh on the
   radio. Three times the slowest refresh (sys.awake, once a second); the
   rest are refreshed every 100 ms. */
#define TELEMETRY_MAX_AGE_MS 3000U

/* Starts the gather task (HELM_FEATURE_TELEMETRY). Not supervised; a
   stalled one shows as every value going FAILED (TELEMETRY_MAX_AGE_MS). */
void telemetry_start(void);

/* Sets a value; the last writer wins. Safe from any task. */
void telemetry_set(TelemetryField field, float value, TelemetryStatus status);

/* Reads a value: the only way an adapter gets telemetry. FAILED when it
   is older than TELEMETRY_MAX_AGE_MS, whatever it was set with; value and
   last_updated_ms as they were. */
void telemetry_get(TelemetryField field, TelemetryEntry *out);

#endif /* HELM_TELEMETRY_H */
