#ifndef HELM_BOARD_NEXUS_XR_H
#define HELM_BOARD_NEXUS_XR_H

#include <stdint.h>

#define HELM_BOARD_NAME "nexus_xr"

/* RadioMaster Nexus-XR: STM32F722RET6, ICM42688P IMU, SPL06-001 baro,
   W25N02KVZEIR flash, 9-pin servo header, ports A/B/C, and on the XR an
   ExpressLRS receiver (two SX1281) on UART5.

   Not buildable yet: board.c #errors until the board is on the bench.
   Pins, timers, DMA and buses come from Rotorflight's
   RDMS-NEXUS_XR.config, the board's own reference design. The HSE crystal
   is in no config and has to be confirmed on the board. */
void board_init(void);

/* Why the chip last restarted (#101). Same as the other boards. */
const char *board_reset_cause(void);
uint32_t board_reset_flags(void);

#endif /* HELM_BOARD_NEXUS_XR_H */
