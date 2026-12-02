#ifndef HELM_BARO_CHIP_H
#define HELM_BARO_CHIP_H

#include <stdbool.h>

/* Between baro.c and the chip file a board selects with custom_helm_baro:
   dps310.c, bmp280.c or baro_stub.c. Same shape as imu_chip.h. */

/* Starts the chip: identity check, factory calibration, continuous
   sampling. False if it didn't answer or isn't the expected chip. */
bool baro_chip_init(void);

/* Reads and compensates pressure (Pa) and temperature (deg C). False on
   a bus failure. */
bool baro_chip_read(float *pressure_pa, float *temperature_c);

#endif /* HELM_BARO_CHIP_H */
