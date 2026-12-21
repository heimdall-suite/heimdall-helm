#ifndef HELM_TEST_BOARD_HAL_H
#define HELM_TEST_BOARD_HAL_H

/* PC tests: the HAL calls Helm's own modules use. A test that needs one
   defines it. */
#include <stdint.h>

uint32_t HAL_GetTick(void);

#endif
