#include "telemetry.h"

#include <stdbool.h>

#include "board_features.h"
#include "FreeRTOS.h"
#include "task.h"
#include "task_priorities.h"

#if HELM_HAS_BARO
#include "baro.h"
#endif
#if HELM_HAS_BATTERY_SENSE
#include "battery.h"
#endif
#if HELM_HAS_GPS_UART_TRANSPORT
#include "gps.h"
#endif
#include "mapping.h"
#if HELM_FEATURE_ATTITUDE
#include "attitude_task.h"
#endif
#if HELM_HAS_EXT_I2C
#include "mag.h"
#endif
#if configGENERATE_RUN_TIME_STATS
#include "board_hal.h" /* SystemCoreClock */
#include "runtime_stats.h"
#endif

/* Gather period. The values behind it change at 1-10 Hz. */
#define TELEMETRY_GATHER_PERIOD_MS 100

/* Full slider travel shown as 0..15 degrees, aoa-boat-controller's
   default, so its radio setup shows the same numbers (#63). Display only:
   control has no degrees yet (#50). */
#define TELEMETRY_AOA_TARGET_MAX_DEG 15.0f

/* Every value in one table. A read or write copies one 12-byte entry in a
   critical section, so a reader never sees half of a write. One queue per
   value did the same, but cost ~90 B of heap each (#163). */
static TelemetryEntry fields[TELEM_FIELD_COUNT];

#if HELM_HAS_BARO || HELM_HAS_BATTERY_SENSE || HELM_HAS_GPS_UART_TRANSPORT || HELM_HAS_EXT_I2C
/* The two status types have the same tiers but are kept apart on
   purpose. No default case, so -Wswitch flags a new tier. */
static TelemetryStatus sensor_status_to_telemetry_status(SensorStatus status) {
    switch (status) {
    case SENSOR_STATUS_OK:
        return TELEM_STATUS_OK;
    case SENSOR_STATUS_STALE:
        return TELEM_STATUS_STALE;
    case SENSOR_STATUS_FAILED:
        return TELEM_STATUS_FAILED;
    }
    return TELEM_STATUS_FAILED;
}
#endif /* HELM_HAS_BARO || HELM_HAS_BATTERY_SENSE || HELM_HAS_GPS_UART_TRANSPORT || HELM_HAS_EXT_I2C */

#if HELM_HAS_BATTERY_SENSE
/* Static sample: BatterySample holds every voltage input, and on
   matek_h743 the gather task's stack ran out with it on the stack. Only
   this task calls it. */
static void gather_battery(void) {
    static BatterySample batterySample;
    battery_get_latest(&batterySample);
    TelemetryStatus const batteryStatus = sensor_status_to_telemetry_status(batterySample.status);
    telemetry_set(TELEM_FIELD_BATTERY_VOLTAGE, batterySample.voltage_v, batteryStatus);
    /* FAILED without a current sensor, so no adapter sends a made-up 0 A. */
    telemetry_set(TELEM_FIELD_BATTERY_CURRENT, batterySample.current_a,
                  batterySample.has_current ? batteryStatus : TELEM_STATUS_FAILED);
}
#endif

#if HELM_FEATURE_ATTITUDE
/* Uncalibrated counts as OK here: the radio shows it either way, and
   control (#50) reads the estimator's own status, not this. */
static void gather_attitude(void) {
    static AttitudeEstimate est; /* off the stack, as gather_battery() */
    attitude_get_latest(&est);
    TelemetryStatus const status =
        (est.status == ATTITUDE_STATUS_OK || est.status == ATTITUDE_STATUS_UNCALIBRATED) ? TELEM_STATUS_OK
                                                                                         : TELEM_STATUS_FAILED;
    telemetry_set(TELEM_FIELD_ATTITUDE_PITCH, est.pitch_deg, status);
    telemetry_set(TELEM_FIELD_ATTITUDE_ROLL, est.roll_deg, status);
}
#endif

#if HELM_HAS_EXT_I2C
/* The heading to whole hundredths, 359.996 wrapping to 0, so every
   adapter's centidegrees are the same and never 36000 (#182). */
static void gather_mag(void) {
    static MagSample m; /* off the stack, as gather_battery() */
    mag_get_latest(&m);
    float heading = (float)(int32_t)(m.heading_deg * 100.0f + 0.5f) / 100.0f;
    if (heading >= 360.0f || heading < 0.0f) {
        heading = 0.0f;
    }
    telemetry_set(TELEM_FIELD_MAG_HEADING, heading,
                  m.heading_valid ? sensor_status_to_telemetry_status(m.status) : TELEM_STATUS_FAILED);
}
#endif

#if configGENERATE_RUN_TIME_STATS
/* How much of the last second the CPU was awake. The cycle counter only
   counts while the core runs, and stops while the idle hook sleeps (WFI),
   so its advance against the clock's cycles in that time is the share
   awake (`diag tasks`). Once a second: the counter is 32 bits and wraps
   after 10-20 s of time awake. */
#define SYS_AWAKE_PERIOD_MS 1000U

static void gather_sys_awake(void) {
    static TickType_t lastTick;
    static uint32_t lastCycles;
    static bool primed;

    TickType_t const tick = xTaskGetTickCount();
    uint32_t const ms = (uint32_t)((tick - lastTick) * portTICK_PERIOD_MS);
    if (primed && ms < SYS_AWAKE_PERIOD_MS) {
        return;
    }
    uint32_t const cycles = runtime_stats_counter();
    if (primed) {
        float const wall = (float)ms * (float)(SystemCoreClock / 1000U);
        float pct = (float)(cycles - lastCycles) * 100.0f / wall;
        if (pct > 100.0f) {
            pct = 100.0f;
        }
        telemetry_set(TELEM_FIELD_SYS_AWAKE, pct, TELEM_STATUS_OK);
    }
    lastTick = tick;
    lastCycles = cycles;
    primed = true;
}
#endif

static void telemetry_gather_task(void *arg) {
    (void)arg;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(TELEMETRY_GATHER_PERIOD_MS));

        /* Heartbeat: uptime in seconds (#17). */
        telemetry_set(TELEM_FIELD_TEST, (float)(xTaskGetTickCount() * portTICK_PERIOD_MS / 1000), TELEM_STATUS_OK);

#if HELM_HAS_BARO
        /* Baro (#33), read at its own 1 s rate; most passes re-read the same
           sample. */
        BaroSample baroSample;
        baro_get_latest(&baroSample);
        TelemetryStatus const baroStatus = sensor_status_to_telemetry_status(baroSample.status);
        telemetry_set(TELEM_FIELD_BARO_PRESSURE, baroSample.pressure_pa, baroStatus);
        telemetry_set(TELEM_FIELD_BARO_TEMPERATURE, baroSample.temperature_c, baroStatus);
#endif

#if HELM_HAS_BATTERY_SENSE
        gather_battery();
#endif

#if HELM_HAS_EXT_I2C
        gather_mag();
#endif

#if HELM_HAS_GPS_UART_TRANSPORT
        GpsFix gpsFix;
        gps_get_latest(&gpsFix);
        TelemetryStatus const gpsStatus = sensor_status_to_telemetry_status(gpsFix.status);
        telemetry_set(TELEM_FIELD_GPS_LATITUDE, gpsFix.latitude_deg, gpsStatus);
        telemetry_set(TELEM_FIELD_GPS_LONGITUDE, gpsFix.longitude_deg, gpsStatus);
        telemetry_set(TELEM_FIELD_GPS_ALTITUDE, gpsFix.altitude_m, gpsStatus);
        telemetry_set(TELEM_FIELD_GPS_SPEED, gpsFix.speed_mps, gpsStatus);
        telemetry_set(TELEM_FIELD_GPS_COURSE, gpsFix.course_deg, gpsStatus);
        telemetry_set(TELEM_FIELD_GPS_SATELLITES, (float)gpsFix.satellites,
                      gpsFix.alive ? TELEM_STATUS_OK : TELEM_STATUS_FAILED);
        TelemetryStatus const timeStatus = gpsFix.time_valid ? TELEM_STATUS_OK : TELEM_STATUS_FAILED;
        telemetry_set(TELEM_FIELD_GPS_DATE,
                      (float)(gpsFix.utc_year * 10000UL + gpsFix.utc_month * 100UL + gpsFix.utc_day), timeStatus);
        telemetry_set(TELEM_FIELD_GPS_TIME,
                      (float)(gpsFix.utc_hour * 10000UL + gpsFix.utc_min * 100UL + gpsFix.utc_sec), timeStatus);
#endif

        /* Target in percent of slider travel in OFF, degrees in LIMIT/ACTIVE, as
           aoa-boat-controller sent it (#63). Always OK: in failsafe, mapping has
           already forced OFF/center, which is the real state. */
        MappingFrame mapping;
        mapping_get_latest(&mapping);
        uint16_t raw = mapping.pitchTarget;
        if (raw < RX_CHANNEL_RAW_MIN) {
            raw = RX_CHANNEL_RAW_MIN;
        } else if (raw > RX_CHANNEL_RAW_MAX) {
            raw = RX_CHANNEL_RAW_MAX;
        }
        float const fraction =
            (float)(raw - RX_CHANNEL_RAW_MIN) / (float)(RX_CHANNEL_RAW_MAX - RX_CHANNEL_RAW_MIN);
        float const target =
            mapping.pitchMode == PITCH_MODE_OFF ? fraction * 100.0f : fraction * TELEMETRY_AOA_TARGET_MAX_DEG;
        telemetry_set(TELEM_FIELD_PITCH_MODE, (float)mapping.pitchMode, TELEM_STATUS_OK);
        telemetry_set(TELEM_FIELD_PITCH_TARGET, target, TELEM_STATUS_OK);

#if HELM_FEATURE_ATTITUDE
        gather_attitude();
#endif

#if configGENERATE_RUN_TIME_STATS
        gather_sys_awake();
#endif
    }
}

void telemetry_start(void) {
    /* Every value FAILED until its source sets it. Before the scheduler
       runs, so nothing reads meanwhile. */
    for (int i = 0; i < TELEM_FIELD_COUNT; i++) {
        fields[i].value = 0.0f;
        fields[i].status = TELEM_STATUS_FAILED;
        fields[i].last_updated_ms = 0U;
    }

    xTaskCreate(telemetry_gather_task, "telemetry", configMINIMAL_STACK_SIZE, NULL,
                TASK_PRIO_SENSORS, NULL);
}

void telemetry_set(TelemetryField field, float value, TelemetryStatus status) {
    TelemetryEntry entry;
    entry.value = value;
    entry.status = status;
    entry.last_updated_ms = xTaskGetTickCount() * portTICK_PERIOD_MS;
    taskENTER_CRITICAL();
    fields[field] = entry;
    taskEXIT_CRITICAL();
}

void telemetry_get(TelemetryField field, TelemetryEntry *out) {
    taskENTER_CRITICAL();
    *out = fields[field];
    taskEXIT_CRITICAL();
    /* Unsigned, so the tick counter's wrap doesn't matter. */
    uint32_t const age = xTaskGetTickCount() * portTICK_PERIOD_MS - out->last_updated_ms;
    if (age > TELEMETRY_MAX_AGE_MS) {
        out->status = TELEM_STATUS_FAILED;
    }
}
