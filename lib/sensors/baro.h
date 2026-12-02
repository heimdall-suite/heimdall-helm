#ifndef HELM_BARO_H
#define HELM_BARO_H

#include "sensors.h"

/* Baro module, built when the board has one (HELM_HAS_BARO). The chip
   driver is chosen per board behind baro_chip.h (dps310.c on matek_h743,
   bmp280.c on afroflight32). Without a working chip it reports FAILED.
   Nothing depends on it yet. */
typedef struct {
    float pressure_pa;    /* station pressure, Pa -- only meaningful when status is OK */
    float temperature_c;  /* chip's own die temperature, deg C -- only meaningful when status is OK */
    SensorStatus status;
} BaroSample;

void baro_start(void);
void baro_get_latest(BaroSample *out);

#endif /* HELM_BARO_H */
