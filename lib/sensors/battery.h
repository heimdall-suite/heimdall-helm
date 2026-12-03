#ifndef HELM_BATTERY_H
#define HELM_BATTERY_H

#include <stdbool.h>
#include <stdint.h>

#include "sensors.h"

/* Battery and supply voltages, and current where the board has a shunt
   (#24): dividers on ADC pins, no chip. board_battery_adc_*() gives raw
   counts; this module scales them with the board's own ratios
   (HELM_BATTERY_VOLTAGE_SCALES). Built when the board has it
   (HELM_HAS_BATTERY_SENSE). */

/* Most voltage inputs any board has (nexus_xr: BEC, EXT-V, BUS). */
#define BATTERY_MAX_VOLTAGES 3

typedef struct {
    /* Every voltage input, in board_features.h's order. */
    float voltages_v[BATTERY_MAX_VOLTAGES];
    uint8_t voltage_count;
    /* The one battery.input picks: what telemetry calls the battery. */
    float voltage_v;
    float current_a;  /* only meaningful when has_current */
    bool has_current; /* the board has a current sensor */
    SensorStatus status;
} BatterySample;

void battery_start(void);
void battery_get_latest(BatterySample *out);

/* Name of voltage input `index` ("BEC"), or "?" past the end. */
char const *battery_voltage_name(uint8_t index);

#endif /* HELM_BATTERY_H */
