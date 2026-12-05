/* PC tests for lib/telemetry/telemetry.c: the gather task fills the table,
   and a value that stops being refreshed reads FAILED (#100), so a
   stalled gather task can't keep a frozen battery voltage looking fresh
   on the radio. telemetry.c runs on the fake FreeRTOS; the sources it
   gathers from are stubbed here. */
#include "telemetry.h"

#include <stdbool.h>
#include <stdio.h>

#include "battery.h"
#include "fake_rtos.h"
#include "gps.h"
#include "mapping.h"

static int failures;

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

/* ---- The sources the gather task reads ---- */

static float batteryVolts = 7.4f;

void battery_get_latest(BatterySample *out) {
    *out = (BatterySample){0};
    out->status = SENSOR_STATUS_OK;
    out->voltage_v = batteryVolts;
}

void gps_get_latest(GpsFix *out) {
    *out = (GpsFix){0};
    out->status = SENSOR_STATUS_FAILED;
}

void mapping_get_latest(MappingFrame *out) {
    *out = (MappingFrame){0};
    out->pitchTarget = RX_CHANNEL_RAW_CENTER;
}

static TelemetryEntry get(TelemetryField field) {
    TelemetryEntry e;
    telemetry_get(field, &e);
    return e;
}

int main(void) {
    fake_tick = 1000;
    telemetry_start();
    check("before the first pass: FAILED", get(TELEM_FIELD_BATTERY_VOLTAGE).status == TELEM_STATUS_FAILED);

    fake_run_task(fake_last_task, 1);
    TelemetryEntry v = get(TELEM_FIELD_BATTERY_VOLTAGE);
    check("after a pass: OK, 7.4 V", v.status == TELEM_STATUS_OK && v.value > 7.39f && v.value < 7.41f);
    check("no fix: GPS FAILED", get(TELEM_FIELD_GPS_LATITUDE).status == TELEM_STATUS_FAILED);

    /* The gather task stops: values age. */
    uint32_t const setAt = v.last_updated_ms;
    fake_tick = setAt + TELEMETRY_MAX_AGE_MS;
    check("TELEMETRY_MAX_AGE_MS old: still OK", get(TELEM_FIELD_BATTERY_VOLTAGE).status == TELEM_STATUS_OK);
    fake_tick = setAt + TELEMETRY_MAX_AGE_MS + 1U;
    v = get(TELEM_FIELD_BATTERY_VOLTAGE);
    check("1 ms older: FAILED", v.status == TELEM_STATUS_FAILED);
    check("... value and time kept", v.value > 7.39f && v.value < 7.41f && v.last_updated_ms == setAt);
    check("every field the same", get(TELEM_FIELD_PITCH_MODE).status == TELEM_STATUS_FAILED &&
                                      get(TELEM_FIELD_TEST).status == TELEM_STATUS_FAILED);

    /* It runs again: fresh. */
    batteryVolts = 7.2f;
    fake_run_task(fake_last_task, 1);
    v = get(TELEM_FIELD_BATTERY_VOLTAGE);
    check("refreshed: OK again, new value", v.status == TELEM_STATUS_OK && v.value < 7.21f);

    /* Across the tick counter's wrap. */
    fake_tick = 0xFFFFFF00U;
    fake_run_task(fake_last_task, 1);
    fake_tick = 0x00000100U; /* about 0.5 s later */
    check("across the tick wrap, 0.5 s: OK", get(TELEM_FIELD_BATTERY_VOLTAGE).status == TELEM_STATUS_OK);
    fake_tick = 0x00001000U; /* about 4 s later */
    check("across the tick wrap, 4 s: FAILED", get(TELEM_FIELD_BATTERY_VOLTAGE).status == TELEM_STATUS_FAILED);

    printf("%s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
