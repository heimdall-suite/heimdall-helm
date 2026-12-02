#include "params_backend.h"

#include <string.h>
#include "stm32f1xx_hal.h"

/* Last 1 KB page of the STM32F103CB's 128 KB flash (FLASH_PAGE_SIZE 0x400
   for medium density), 0x0801FC00, far from the firmware at 0x08000000.
   A page this small erases quickly, unlike the H743's 128 KB sector. */
static uint32_t const kPageBase = 0x0801FC00U;

/* F1 programs 16-bit halfwords only, so the region size must be even. */
_Static_assert(PARAMS_REGION_SIZE % 2U == 0U,
               "PARAMS_REGION_SIZE must be a multiple of F1's 2-byte halfword program size");

void params_backend_read(uint32_t offset, void *dest, uint32_t len) {
    /* Flash is directly memory-mapped and readable -- no HAL call
       needed, same as stm32h7.c's own read path. */
    memcpy(dest, (void const *)(kPageBase + offset), len);
}

bool params_backend_write(uint32_t const *src, uint32_t len) {
    if (len > PARAMS_REGION_SIZE) {
        return false;
    }
    uint16_t const *halfwords = (uint16_t const *)src;

    HAL_FLASH_Unlock();
    /* F1 has no "all errors" flag macro; clear both of its flags. */
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_PGERR | FLASH_FLAG_WRPERR);

    FLASH_EraseInitTypeDef eraseInit = {0};
    eraseInit.TypeErase = FLASH_TYPEERASE_PAGES;
    eraseInit.PageAddress = kPageBase;
    eraseInit.NbPages = 1;
    uint32_t pageError = 0;

    /* pageError is 0xFFFFFFFF on success, else the first failed page: check
       it as well as the return value. */
    bool ok = (HAL_FLASHEx_Erase(&eraseInit, &pageError) == HAL_OK) && (pageError == 0xFFFFFFFFU);

    for (uint32_t i = 0; ok && i < len; i += 2U) {
        ok = HAL_FLASH_Program(FLASH_TYPEPROGRAM_HALFWORD, kPageBase + i, halfwords[i / 2U]) == HAL_OK;
    }

    HAL_FLASH_Lock();

    return ok;
}
