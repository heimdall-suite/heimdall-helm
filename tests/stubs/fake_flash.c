/* PC tests: params_backend.h over RAM, erased at start, for tests that
   link lib/params/params.c. test_params.c has its own, with failures. */
#include "params_backend.h"

#include <string.h>

static uint8_t flash[PARAMS_REGION_SIZE];
static int erased;

void params_backend_read(uint32_t offset, void *dest, uint32_t len) {
    if (!erased) {
        memset(flash, 0xFF, sizeof(flash));
        erased = 1;
    }
    memcpy(dest, &flash[offset], len);
}

bool params_backend_write(uint32_t const *src, uint32_t len) {
    memset(flash, 0xFF, sizeof(flash));
    memcpy(flash, src, len);
    erased = 1;
    return true;
}
