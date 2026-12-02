#ifndef HELM_BOARD_AFROFLIGHT32_H
#define HELM_BOARD_AFROFLIGHT32_H

#include <stdbool.h>
#include <stdint.h>

#define HELM_BOARD_NAME "afroflight32"

/* Called once from main.c, after HAL_Init(), before the scheduler starts.
   Brings up this board's clock tree and any other early, board-specific
   peripheral init that has to happen before modules/drivers touch
   hardware. */
void board_init(void);

/* Why the chip last restarted, read and cleared in board_init() (#101):
   "watchdog", "software", "power-on", "brownout", "reset pin", ...
   board_reset_flags() is the raw register value, for diagnostics. */
const char *board_reset_cause(void);
uint32_t board_reset_flags(void);

/* Toggles the onboard "CAL" LED (PB4, cleanflight's LED1_PIN on this
   board) -- pin/polarity ported from aoa-boat-controller's real,
   currently-running firmware for this exact physical board
   (include/pins_naze32.h: `#define PIN_CAL_LED PB4`, active-LOW --
   "board sinks current through them to light", confirmed on real
   hardware at that project's original bring-up). PB4 is JTAG-shared
   (NJTRST) but freed by board.c's own AFIO SWJ-NOJTAG remap
   (system_clock_config(), already needed there for an unrelated pin).
   Used by lib/debug/heartbeat.c as a visible "is the scheduler alive"
   signal, gated on this board's HELM_HAS_DEBUG_LED. */
void board_led_toggle(void);

/* IWDG (STM32F1's independent, LSI-clocked watchdog) -- issue #11,
   porting #5's matek_h743 (STM32H7) IWDG to this board. Called exactly
   once, from lib/supervisor/supervisor.c's task on its own first pass
   (gated on HELM_HAS_IWDG): starting it is a one-way door in hardware
   (no software disable exists once running), so it must not start
   before something is actually committed to feeding it. See board.c for
   the prescaler/reload derivation, which differs from H7's despite the
   register shape being the same -- this chip's LSI runs at a different
   nominal frequency. */
void board_iwdg_init(void);

/* Feeds (reloads) the running IWDG counter -- called once per pass from
   the same supervisor task, after board_iwdg_init(). Must never be
   called from anywhere else: the entire safety property depends on
   this only happening when the supervisor's own loop is still actually
   scheduling, not on demand. */
void board_iwdg_refresh(void);

/* Onboard I2C2 -- SCL=PB10, SDA=PB11. Confirmed against cleanflight's
   real target.h (I2C_DEVICE = I2CDEV_2) for this exact board family,
   cross-checked against this project's sibling aoa-boat-controller's
   include/pins_naze32.h (issue #27). This bus carries both the onboard
   MPU6500 IMU (address 0x68) and, per board_features.h's HELM_HAS_BARO
   comment, a BMP280 baro at a different address (0x76) -- these
   primitives are bus-level, not IMU-specific, so a future baro driver
   can share the same bus/init without its own copy.
   board_i2c2_init() is safe to call more than once (idempotent):
   whichever driver starts first brings the peripheral up, the other
   just no-ops. */
void board_i2c2_init(void);

/* Returns true on ack, false on a bus/communication failure (NACK,
   timeout, arbitration loss -- see board.c for exactly which HAL
   errors map to false). */
bool board_i2c2_write_reg(uint8_t devAddr, uint8_t reg, uint8_t value);
bool board_i2c2_read_regs(uint8_t devAddr, uint8_t reg, uint8_t *buf, uint8_t len);

#endif /* HELM_BOARD_AFROFLIGHT32_H */
