#ifndef HELM_PARAMS_BACKEND_H
#define HELM_PARAMS_BACKEND_H

#include <stdbool.h>
#include <stdint.h>

/* Between params.c and the flash file a board selects with
   custom_helm_params_backend: stm32h7.c or stm32f1.c. Not public. */

/* Size of the region params.c reads and writes as one record, the same
   on both chips. The erase unit behind it is much larger on the H743 (a
   128 KB sector) than on the F103 (a 1 KB page). Keep it a multiple of 32
   (H7 programs 32-byte words). */
/* Grown 256->512 for #66 (73 params, 297 bytes). Keep it a multiple of
   32 (H7's FLASHWORD). */
#define PARAMS_REGION_SIZE 512U

/* Reads len bytes at offset into the region (not a flash address). Flash
   is memory-mapped, so this can't fail; params.c checks the bounds. */
void params_backend_read(uint32_t offset, void *dest, uint32_t len);

/* Erases the region and programs `len` bytes of src at its start; src
   must be readable up to the next multiple of 32 bytes.

   Returns false if the erase or any program step failed, and then the
   setting must be treated as not saved. Every HAL result must be checked:
   aoa-boat-controller's ConfigFlash didn't, the suspected cause of a
   flash that later failed to erase (#32). */
bool params_backend_write(uint32_t const *src, uint32_t len);

#endif /* HELM_PARAMS_BACKEND_H */
