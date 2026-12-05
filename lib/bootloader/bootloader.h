#ifndef HELM_BOOTLOADER_H
#define HELM_BOOTLOADER_H

/* `dfu`: restart into the chip's ROM bootloader, to flash over the same
   cable as the CLI without holding BOOT0. One file per chip (stm32h7.c
   USB DFU, stm32f1.c serial); a board opts in through platformio.ini's
   custom_helm_bootloader. Call only when HELM_HAS_ROM_BOOTLOADER_JUMP. */

/* First thing in main(), before HAL_Init()/board_init() touch a clock. If
   bootloader_request_dfu() asked for it, jumps into the bootloader and
   never returns; otherwise returns. Must ignore stale state left after a
   power cycle. main() then points VTOR at this firmware's own table, which
   a bootloader's "Go"/"leave" leaves at the ROM's (#104). */
void bootloader_jump_if_requested(void);

/* Persists a "boot into DFU" request, then resets. bootloader_jump_if_requested()
   picks it up on the next boot. Never returns. */
void bootloader_request_dfu(void);

#endif /* HELM_BOOTLOADER_H */
