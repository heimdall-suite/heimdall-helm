#include "params_backend.h"

#include <string.h>
#include "stm32f7xx_hal.h"

/* Last 128 KB sector of the STM32F722RET6's 512 KB flash: sector 7,
   0x08060000. ci_check.py keeps the firmware below 70 % of flash, well
   short of it. Saves and reads back on nexus_xr (2026-12-03).

   Erasing 128 KB takes 1-2 s on F7, longer than the H743 (#97). Reads
   go straight to flash: board.c leaves the data cache off, so a read
   after a write never sees stale data. */
static uint32_t const kSectorBase = 0x08060000U;
static uint32_t const kSector = FLASH_SECTOR_7;

/* F7 programs 32-bit words here (voltage range 3). */
_Static_assert(PARAMS_REGION_SIZE % 4U == 0U,
               "PARAMS_REGION_SIZE must be a multiple of the 4-byte word program size");

void params_backend_read(uint32_t offset, void *dest, uint32_t len) {
    memcpy(dest, (void const *)(kSectorBase + offset), len);
}

/* The F722 has one flash bank: while the sector erases, nothing that runs
   from flash runs, interrupts included, so the watchdog can't be fed. Its
   250 ms ran out on the first save on nexus_xr (2026-12-03). So the
   timeout is stretched to the longest the IWDG can do (/256, 4095: about
   30 s) for the erase and put back afterwards. Writing the key 0x5555
   only unlocks PR/RLR and 0xAAAA only reloads: neither starts a watchdog
   that isn't running. PR/RLR writes are ignored while an earlier one is
   still being applied, hence the waits on SR. */
static void iwdg_wait_idle(void) {
    while ((IWDG->SR & (IWDG_SR_PVU | IWDG_SR_RVU)) != 0U) {
    }
}

static void iwdg_set(uint32_t prescaler, uint32_t reload) {
    iwdg_wait_idle();
    IWDG->KR = 0x5555U;
    IWDG->PR = prescaler;
    IWDG->RLR = reload;
    iwdg_wait_idle();
    IWDG->KR = 0xAAAAU;
}

bool params_backend_write(uint32_t const *src, uint32_t len) {
    if (len > PARAMS_REGION_SIZE) {
        return false;
    }

    iwdg_wait_idle();
    uint32_t const savedPrescaler = IWDG->PR;
    uint32_t const savedReload = IWDG->RLR;
    iwdg_set(IWDG_PR_PR, IWDG_RLR_RL);

    HAL_FLASH_Unlock();
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_EOP | FLASH_FLAG_OPERR | FLASH_FLAG_WRPERR | FLASH_FLAG_PGAERR |
                           FLASH_FLAG_PGPERR | FLASH_FLAG_ERSERR);

    FLASH_EraseInitTypeDef eraseInit = {0};
    eraseInit.TypeErase = FLASH_TYPEERASE_SECTORS;
    eraseInit.Sector = kSector;
    eraseInit.NbSectors = 1;
    eraseInit.VoltageRange = FLASH_VOLTAGE_RANGE_3;
    uint32_t sectorError = 0;

    /* sectorError is 0xFFFFFFFF on success, else the first failed sector:
       HAL_OK alone doesn't prove the erase. */
    bool ok = (HAL_FLASHEx_Erase(&eraseInit, &sectorError) == HAL_OK) && (sectorError == 0xFFFFFFFFU);

    for (uint32_t i = 0; ok && i < len; i += 4U) {
        ok = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, kSectorBase + i, src[i / 4U]) == HAL_OK;
    }

    HAL_FLASH_Lock();

    iwdg_set(savedPrescaler, savedReload);

    return ok;
}
