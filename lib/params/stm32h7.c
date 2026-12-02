#include "params_backend.h"

#include <string.h>
#include "stm32h7xx_hal.h"

/* Last 128 KB sector of the STM32H743VIT6's 2 MB flash: bank 2, sector 7,
   0x081E0000, far from the firmware at 0x08000000. The same sector
   aoa-boat-controller uses on this board, but with every HAL result
   checked. */
static uint32_t const kSectorBase = 0x081E0000U;
static uint32_t const kBank = FLASH_BANK_2;
static uint32_t const kSector = FLASH_SECTOR_7;

/* H7 programs 32 bytes at a time, so the region size must be a multiple
   of 32. */
_Static_assert(PARAMS_REGION_SIZE % 32U == 0U,
               "PARAMS_REGION_SIZE must be a multiple of H7's 32-byte FLASHWORD program size");

void params_backend_read(uint32_t offset, void *dest, uint32_t len) {
    /* Flash is directly memory-mapped and readable -- no HAL call
       needed, same as ConfigFlash::readBytes(). */
    memcpy(dest, (void const *)(kSectorBase + offset), len);
}

bool params_backend_write(uint32_t const *src, uint32_t len) {
    if (len > PARAMS_REGION_SIZE) {
        return false;
    }

    HAL_FLASH_Unlock();
    /* H7's error flags are per bank: bank 2's. */
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_ALL_ERRORS_BANK2);

    FLASH_EraseInitTypeDef eraseInit = {0};
    eraseInit.TypeErase = FLASH_TYPEERASE_SECTORS;
    eraseInit.Banks = kBank;
    eraseInit.Sector = kSector;
    eraseInit.NbSectors = 1;
    eraseInit.VoltageRange = FLASH_VOLTAGE_RANGE_3;
    uint32_t sectorError = 0;

    /* sectorError is 0xFFFFFFFF on success, else the first failed sector:
       HAL_OK alone doesn't prove the erase. */
    bool ok = (HAL_FLASHEx_Erase(&eraseInit, &sectorError) == HAL_OK) && (sectorError == 0xFFFFFFFFU);

    for (uint32_t i = 0; ok && i < len; i += 32U) {
        ok = HAL_FLASH_Program(FLASH_TYPEPROGRAM_FLASHWORD, kSectorBase + i, (uint32_t)src + i) == HAL_OK;
    }

    HAL_FLASH_Lock();

    return ok;
}
