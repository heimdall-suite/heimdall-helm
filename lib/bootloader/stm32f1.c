#include "bootloader.h"
#include "stm32f1xx_hal.h"
#include <stdbool.h>

/* `dfu` on afroflight32 (#28): restart into the STM32F103's ROM serial
   bootloader (AN3155, 8E1), reached over the same USART1 the CLI uses, not
   USB DFU.

   As in Cleanflight's system_stm32f10x.c: set a flag, reset, and check the
   flag first thing at boot, because the ROM bootloader expects reset
   state and a jump from running firmware wouldn't give it that. Jump
   address 0x1FFFF000 (AN2606, low/medium-density F10x).

   Unlike Cleanflight, the flag lives in a backup register (BKP, which
   survives a soft reset by design) instead of a fixed SRAM address that
   could collide with this firmware's memory layout. stm32h7.c does the
   same on its chip. */

/* F1's backup registers start at DR1 (H7 has DR0) and are 16 bits wide. */
#define BOOT_REQUEST_BKP_REGISTER RTC_BKP_DR1
#define BOOT_REQUEST_MAGIC 0xB007U

/* ROM bootloader vector table: MSP at +0, reset vector at +4. */
static uint32_t *const kSysMemBootVectorTable = (uint32_t *)0x1FFFF000U;

typedef void (*BootJumpFn)(void);

/* Backup register access on F1: PWR and BKP clocks, then DBP. Unlike H7,
   no RTC needs enabling. */
static void enable_backup_register_access(void) {
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_RCC_BKP_CLK_ENABLE();
    HAL_PWR_EnableBkUpAccess();
}

/* Loads the bootloader's stack pointer and jumps to its reset vector.
   Runs before HAL_Init(), so everything is still in reset state. */
static void jump_to_system_bootloader(void) {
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
    uint32_t const backupValue = HAL_RTCEx_BKUPRead(&rtcHandle, BOOT_REQUEST_BKP_REGISTER);

    if (wasSoftReset && backupValue == BOOT_REQUEST_MAGIC) {
        /* Consume it, so the next reset boots normally. */
        HAL_RTCEx_BKUPWrite(&rtcHandle, BOOT_REQUEST_BKP_REGISTER, 0);
        jump_to_system_bootloader();
    }

    /* After the serial bootloader's "Go" (not a reset), VTOR still points
       at the bootloader's vector table, so the first interrupt would hang. */
    SCB->VTOR = FLASH_BASE;
}

void bootloader_request_dfu(void) {
    enable_backup_register_access();

    RTC_HandleTypeDef rtcHandle = {0};
    HAL_RTCEx_BKUPWrite(&rtcHandle, BOOT_REQUEST_BKP_REGISTER, BOOT_REQUEST_MAGIC);

    __disable_irq();
    NVIC_SystemReset();
}
