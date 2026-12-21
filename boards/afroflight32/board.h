#ifndef HELM_BOARD_AFROFLIGHT32_H
#define HELM_BOARD_AFROFLIGHT32_H

#include <stdbool.h>
#include <stdint.h>

#define HELM_BOARD_NAME "afroflight32"

/* Called once from main.c, after HAL_Init() and before the scheduler:
   reset cause, clock tree, LED. */
void board_init(void);

/* Why the chip last restarted, read and cleared in board_init() (#101):
   "watchdog", "software", "power-on", "reset pin"... The F1 has no
   brownout flag. board_reset_flags() is the raw RCC->CSR. */
const char *board_reset_cause(void);
uint32_t board_reset_flags(void);

/* The "CAL" LED, PB4, active low (aoa-boat-controller's pins_naze32.h;
   Cleanflight's LED1_PIN). PB4 is a JTAG pin until system_clock_config()
   turns JTAG off. Blinked by lib/debug/heartbeat.c. */
void board_led_toggle(void);

/* The independent watchdog (#11). Started once by main() right after
   HAL_Init() (HELM_HAS_IWDG, #144), so start-up is covered too; can't be
   stopped once on. */
void board_iwdg_init(void);

/* Feeds the watchdog. Only the supervisor calls it, after a complete
   sweep: anything else feeding it would hide a stuck supervisor. */
void board_iwdg_refresh(void);

/* I2C2: SCL PB10, SDA PB11 (#27; Cleanflight's target.h and
   aoa-boat-controller agree). The MPU6500 IMU (0x68) and the BMP280 baro
   (0x76) share it. Init may be called more than once: whichever driver
   starts first sets it up. */
void board_i2c2_init(void);

/* False on NACK, bus error, arbitration loss or a timeout: a stuck bus
   costs the caller some tens of ms, then the controller is reset. */
bool board_i2c2_write_reg(uint8_t devAddr, uint8_t reg, uint8_t value);
bool board_i2c2_read_regs(uint8_t devAddr, uint8_t reg, uint8_t *buf, uint8_t len);

/* The F103's own temperature sensor (#22), deg C. Uncalibrated: the
   datasheet's typical line, so it can be tens of degrees off on a given
   chip; only change means something. False if the conversion times out. */
bool board_cpu_temp_read_c(float *out);

#endif /* HELM_BOARD_AFROFLIGHT32_H */
