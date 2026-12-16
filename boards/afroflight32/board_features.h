#ifndef HELM_BOARD_FEATURES_H
#define HELM_BOARD_FEATURES_H

/* afroflight32 (Naze32 Rev6): STM32F103, 20 KB RAM, 128 KB flash. Pin and
   chip facts come from aoa-boat-controller's work on the same board. */

/* HELM_HAS_*: what is physically on the board. */
#define HELM_HAS_IMU 1   /* MPU6500, I2C2 */
/* Rows: the board's forward, right and down (arrow forward), in chip
   axes (#75). Checked on the bench 2026-12-14 by tilting and turning
   the board (#85). */
#define HELM_IMU_CHIP_TO_BOARD {{1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}}
#define HELM_HAS_BARO 1  /* BMP280 on I2C2 at 0x76 (IMU at 0x68); chip ID 0x58
                             read back in aoa-boat-controller */
#define HELM_HAS_MAG 0   /* not known to be wired */
#define HELM_HAS_BLACKBOX_STORAGE 1 /* 2 MB SPI NOR on SPI2 */
#define HELM_HAS_SPI_NAND 0
#define HELM_HAS_BATTERY_SENSE 0 /* no voltage/current sensing on this board (#46) */
#define HELM_HAS_CPU_TEMP 1 /* the F103's own sensor, ADC1; uncalibrated (#22) */
#define HELM_HAS_HSE_MEASUREMENT 0 /* 12 MHz crystal, confirmed by the owner */

/* HELM_FEATURE_*: what Helm runs on it. Kept smaller than matek_h743's:
   RAM is the limit here. */
#define HELM_FEATURE_BLACKBOX 1        /* storage exists; nothing logs yet (#43, #45) */
/* The protocol-independent telemetry table (#16), separate from the
   S.Port adapter below (#18). */
#define HELM_FEATURE_TELEMETRY 1
#define HELM_FEATURE_TELEMETRY_SPORT 1 /* wanted on every board */
#define HELM_FEATURE_TELEMETRY_CRSF 1  /* wanted on every board */
/* The estimator (#49), lib/control/attitude_task.c, fed the mean of
   each 20 ms of the MPU6500's FIFO (#169). */
#define HELM_FEATURE_ATTITUDE 1
#define HELM_FEATURE_PARAMS_PERSIST 1  /* lib/params/stm32f1.c, a 1 KB flash page (#32) */
#define HELM_FEATURE_RADIO_CFG 0       /* no receiver link yet (#29), and RAM */

/* CLI over USART1, which the board's onboard USB-serial converter is
   wired to: not native USB (#12, #13). */
#define HELM_FEATURE_CLI 1

/* `dfu` jumps into the chip's serial ROM bootloader (AN3155) over the
   same USART1 (#28), not USB DFU despite the flag's name. A separate
   flag from HELM_FEATURE_CLI: cli.c gates `dfu` on this one. */
#define HELM_HAS_ROM_BOOTLOADER_JUMP 1

/* board_led_toggle() drives PB4, the "CAL" LED. */
#define HELM_HAS_DEBUG_LED 1

/* Watchdog, fed by the supervisor (#11). */
#define HELM_HAS_IWDG 1

/* Receiver protocol without a settings store, and the default of
   `input.protocol`. Exactly one must be 1. */
#define HELM_RX_DEFAULT_PROTOCOL_SBUS 1
#define HELM_RX_DEFAULT_PROTOCOL_CRSF 0

/* Ports a user can assign (#53, .docs/hardware.md): whether a port letter
   exists and which transports it can carry. HELM_HAS_SBUS_UART etc. below
   say instead that a role is wired and working. USART3 and I2C1 have no
   free pins, and USART1 is the CLI's, so they get no letter. */
#define HELM_HAS_PORT_A_UART 1 /* USART2, PA2/PA3, silk `3`/`4` */
#define HELM_HAS_PORT_B_I2C 1  /* I2C2, PB10/PB11, silk `SDA`/`SCL`; carries the IMU and baro */

/* No receiver input yet, SBUS or CRSF (#29): rx reports FAILSAFE. */
#define HELM_HAS_SBUS_UART 0
#define HELM_HAS_CRSF_UART 0
#define HELM_HAS_CRSF_TX 0

/* No S.Port transport (#30). */
#define HELM_HAS_SPORT_UART 0

/* No GPS UART (#46). Port A, the only UART, is the receiver's. */
#define HELM_HAS_GPS_UART_TRANSPORT 0

/* No external I2C bus driver; port B carries the onboard IMU and baro. */
#define HELM_HAS_EXT_I2C 0

/* OUT1-6, from aoa-boat-controller's pin headers. Pins and timers:
   board_servo.h. */
#define HELM_SERVO_COUNT 6
/* Silkscreen labels, in output order. */
#define HELM_OUTPUT_NAMES {"OUT1", "OUT2", "OUT3", "OUT4", "OUT5", "OUT6"}

/* Default ports (#54-#56), so a fresh board claims what is wired. Values
   are params.h's port index (A=0) and PARAM_PORT_SOURCE_*. */
#define HELM_GPS_DEFAULT_PORT PARAM_PORT_UNSET /* no GPS UART */
#define HELM_GPS_DEFAULT_SOURCE PARAM_PORT_SOURCE_NONE
#define HELM_MAG_DEFAULT_PORT PARAM_PORT_UNSET
#define HELM_MAG_DEFAULT_SOURCE PARAM_PORT_SOURCE_NONE
#define HELM_INPUT_DEFAULT_PORT 0U /* A, USART2: SBUS (#52) */
#define HELM_INPUT_DEFAULT_SOURCE PARAM_PORT_SOURCE_DIRECT
#define HELM_TELEMETRY_DEFAULT_PORT PARAM_PORT_UNSET /* no S.Port UART */
#define HELM_TELEMETRY_DEFAULT_SOURCE PARAM_PORT_SOURCE_NONE

/* Bench-only Test function (#79). Only [env:matek_h743_test] turns it on. */
#ifndef HELM_FEATURE_TEST_FUNCTION
#define HELM_FEATURE_TEST_FUNCTION 0
#endif

/* Size of the supervisor's module table (#80): 7 register today; each entry costs RAM (about 90 bytes). Too small stops the
   board at boot (supervisor_register()). */
#define HELM_SUPERVISOR_MAX_MODULES 8

#endif /* HELM_BOARD_FEATURES_H */
