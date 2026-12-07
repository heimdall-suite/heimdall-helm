#include "bootloader.h"
#include "stm32f7xx_hal.h"
#include <stdbool.h>

/* `dfu` on nexus_xr: restart into the STM32F722's ROM USB DFU bootloader
   (0483:df11). The same scheme as stm32h7.c, from Betaflight's
   system_stm32f7xx.c and persistent.c: a flag in an RTC backup register,
   a reset, and a check first thing at boot. Bench-verified (#125); the
   FC button is the fallback way into DFU. */

/* Backup register holding the request; nothing else uses them. */
#define BOOT_REQUEST_BKP_REGISTER RTC_BKP_DR0

/* Unlikely to be found in a register left over from other firmware. */
#define BOOT_REQUEST_MAGIC 0xB007D0FEU

/* System memory on F72x/F73x (AN2606): the ROM bootloader's vector table. */
static uint32_t *const kSysMemBootVectorTable = (uint32_t *)0x1FF00000U;

typedef void (*BootJumpFn)(void);

/* Backup register access on F7: the PWR clock, DBP, the RTC, and on
   F72x/F73x the RTC's own APB clock (RCC_APB1ENR_RTCEN). That clock is on
   after a reset, but not when the ROM bootloader starts the firmware
   after a flash (dfu-util's leave, no reset): without it the request
   below was silently lost, so every other `dfu` booted Helm again
   instead of DFU. */
static void enable_backup_register_access(void) {
    __HAL_RCC_PWR_CLK_ENABLE();
#ifdef __HAL_RCC_RTC_CLK_ENABLE
    __HAL_RCC_RTC_CLK_ENABLE();
#endif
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
    bool const wasSoftReset = (RCC->CSR & RCC_CSR_SFTRSTF) != 0;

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
