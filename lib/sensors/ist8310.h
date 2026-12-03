#ifndef HELM_IST8310_H
#define HELM_IST8310_H

#include <stdbool.h>
#include <stdint.h>

/* iSentek IST8310 magnetometer over board_ext_i2c_*() (#57). The
   compass in Holybro's M9N GPS modules, among others. Only the chip's
   registers; mag.c owns timing, retries and status.

   Values are in the chip's own axes, in microtesla, 0.3 uT per count.
   Turning them into the boat's axes is a later step (heading needs it,
   nothing else uses the compass yet). */

/* The address is set by two pins: 0x0C-0x0F. Holybro uses 0x0E. */
#define IST8310_ADDR_FIRST 0x0CU
#define IST8310_ADDR_LAST 0x0FU

#define IST8310_WHO_AM_I_VALUE 0x10U

/* Soft reset. The chip needs a few ms before ist8310_configure(). */
bool ist8310_reset(uint8_t addr);

/* Checks the ID and sets 16-sample averaging on all axes. False if
   nothing answers, the ID is wrong, or a write fails. */
bool ist8310_configure(uint8_t addr);

/* Starts one measurement; the chip goes back to standby after it. With
   16-sample averaging it takes under 10 ms. */
bool ist8310_trigger(uint8_t addr);

typedef enum {
    IST8310_READ_OK,
    IST8310_READ_NOT_READY, /* no new measurement since the last read */
    IST8310_READ_FAILED,    /* the bus failed */
} Ist8310Read;

/* Reads the measurement started by ist8310_trigger(). field_ut is only
   written when the result is OK. */
Ist8310Read ist8310_read(uint8_t addr, float field_ut[3]);

#endif /* HELM_IST8310_H */
