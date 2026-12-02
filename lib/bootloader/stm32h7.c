#include "bootloader.h"
#include "stm32h7xx_hal.h"
#include <stdbool.h>

/* `dfu` on matek_h743: restart into the STM32H743's ROM USB DFU bootloader
   (0483:df11). From aoa-boat-controller's RomBootloader, which follows
   Betaflight's system_stm32h7xx.c and persistent.c: a flag in an RTC
   backup register, a reset, and a check first thing at boot. */

/* Backup register holding the request; nothing else uses them. */
#define BOOT_REQUEST_BKP_REGISTER RTC_BKP_DR0

/* Unlikely to be found in a register left over from other firmware. */
#define BOOT_REQUEST_MAGIC 0xB007D0FEU

/* ROM bootloader vector table for H74x/H75x, as Betaflight's
   SYSMEMBOOT_VECTOR_TABLE: not the 0x1FF00000 region base AN2606 lists. */
static uint32_t *const kSysMemBootVectorTable = (uint32_t *)0x1FF09800U;

typedef void (*BootJumpFn)(void);

/* Backup register access on H7: DBP and the RTC. H7 doesn't gate the
   PWR clock as F4/F7 do. */
static void enable_backup_register_access(void) {
    HAL_PWR_EnableBkUpAccess();
    __HAL_RCC_RTC_ENABLE();

    RTC_HandleTypeDef rtcHandle = {0};
    rtcHandle.Instance = RTC;
    __HAL_RTC_WRITEPROTECTION_ENABLE(&rtcHandle);
    __HAL_RTC_WRITEPROTECTION_DISABLE(&rtcHandle);
}

/* Loads the bootloader's stack pointer and jumps to its reset vector.
   Runs before HAL_Init(), so everything is still in reset state. */
static void jump_to_system_bootloader(void) {
    __HAL_RCC_SYSCFG_CLK_ENABLE();

    uint32_t const bootStack = kSysMemBootVectorTable[0];
    BootJumpFn const sysMemBootJump = (BootJumpFn)kSysMemBootVectorTable[1];

    __set_MSP(bootStack);
    sysMemBootJump();

    for (;;) {
        /* unreachable -- sysMemBootJump() never returns */
    }
}

void bootloader_jump_if_requested(void) {
    /* Only after a software reset: a power cycle can leave old backup
       register contents behind. */
    bool const wasSoftReset = (RCC->RSR & RCC_RSR_SFTRSTF) != 0;

    enable_backup_register_access();

    RTC_HandleTypeDef rtcHandle = {0};
    rtcHandle.Instance = RTC;
    uint32_t const backupValue = HAL_RTCEx_BKUPRead(&rtcHandle, BOOT_REQUEST_BKP_REGISTER);

    if (wasSoftReset && backupValue == BOOT_REQUEST_MAGIC) {
        /* Consume it, so the next reset boots normally. */
        HAL_RTCEx_BKUPWrite(&rtcHandle, BOOT_REQUEST_BKP_REGISTER, 0);
        jump_to_system_bootloader();
    }
}

void bootloader_request_dfu(void) {
    enable_backup_register_access();

    RTC_HandleTypeDef rtcHandle = {0};
    rtcHandle.Instance = RTC;
    HAL_RTCEx_BKUPWrite(&rtcHandle, BOOT_REQUEST_BKP_REGISTER, BOOT_REQUEST_MAGIC);

    __disable_irq();
    NVIC_SystemReset();
}
