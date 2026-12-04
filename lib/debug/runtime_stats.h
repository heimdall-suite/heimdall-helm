#ifndef RUNTIME_STATS_H
#define RUNTIME_STATS_H

#include <stdint.h>

/* The clock FreeRTOS's run-time stats count in (configGENERATE_RUN_TIME_STATS,
   `diag tasks`): the core's cycle counter, one count per CPU clock. 32 bits,
   so it wraps every 10-20 s at 216-400 MHz; only differences over a shorter
   window mean anything. FreeRTOSConfig.h maps portCONFIGURE_TIMER_FOR_RUN_TIME_STATS
   and portGET_RUN_TIME_COUNTER_VALUE onto these. */
void runtime_stats_counter_start(void);
uint32_t runtime_stats_counter(void);

#endif /* RUNTIME_STATS_H */
