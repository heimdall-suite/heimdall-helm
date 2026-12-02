#ifndef HELM_BATTERY_H
#define HELM_BATTERY_H

#include "sensors.h"

/* Battery voltage and current (#24): a divider and a shunt on ADC pins,
   no chip. board_battery_adc_*() gives raw counts; this module scales
   them. Built when the board has it (HELM_HAS_BATTERY_SENSE). */
typedef struct {
    float voltage_v; /* only meaningful when status is OK */
    float current_a; /* only meaningful when status is OK */
    SensorStatus status;
} BatterySample;

void battery_start(void);
void battery_get_latest(BatterySample *out);

#endif /* HELM_BATTERY_H */
