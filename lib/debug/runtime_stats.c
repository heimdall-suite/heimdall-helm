#include "runtime_stats.h"

#include "board_hal.h" /* CMSIS: CoreDebug, DWT */

/* Called once by vTaskStartScheduler(). The cycle counter is part of the
   debug unit (DWT), which is off until TRCENA is set. The Cortex-M7 also
   locks the DWT's registers against writes until the unlock key is in LAR;
   the M3 has no such lock. */
void runtime_stats_counter_start(void) {
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
#if (__CORTEX_M == 7U)
    DWT->LAR = 0xC5ACCE55U;
#endif
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

uint32_t runtime_stats_counter(void) {
    return DWT->CYCCNT;
}
