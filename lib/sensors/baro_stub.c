#include "baro_chip.h"

/* baro_chip.h for a board without a baro driver (nexus_xr, which probably
   has an SPL06-001): always fails. The default custom_helm_baro. */

bool baro_chip_init(void) {
    return false;
}

bool baro_chip_read(float *pressure_pa, float *temperature_c) {
    (void)pressure_pa;
    (void)temperature_c;
    return false;
}
