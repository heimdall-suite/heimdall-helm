#ifndef HELM_BOARD_FEATURES_H
#define HELM_BOARD_FEATURES_H

/* matek_h743 (Matek H743-WLITE): the bench board, with the most RAM and
   flash, so nothing is cut for space. Pin and chip facts come from
   aoa-boat-controller's work on the same board. */

/* HELM_HAS_*: what is physically on the board. */
#define HELM_HAS_IMU 1   /* ICM42688P, SPI1 */
/* Rows: the board's forward, right and down (arrow forward), in chip
   axes (#75). The chip sits upside down on the PCB. */
#define HELM_IMU_CHIP_TO_BOARD {{-1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}
/* The IMU task's stack, in minimal stacks: one left 76 bytes free once
   the FIFO ran at 4 kHz (#43). */
#define HELM_IMU_STACK_MINIMALS 2
#define HELM_HAS_BARO 1  /* DPS310, I2C2 */
#define HELM_HAS_MAG 0   /* none onboard; an external one is mag.* on port H (#57) */
#define HELM_HAS_BLACKBOX_STORAGE 0 /* no logging storage driver yet (#44) */
#define HELM_HAS_SPI_NAND 0
#define HELM_HAS_BATTERY_SENSE 1 /* power board, ADC1: PC0 voltage, PC1 current (#24) */
/* Scales from aoa-boat-controller: voltage 21.0, checked against a 9.85 V
   battery (11.0, used by other Matek H743 variants, read about half);
   current 66.7 A per volt, from Matek's manual, not checked against a
   known load. */
#define HELM_BATTERY_VOLTAGE_COUNT 1
#define HELM_BATTERY_VOLTAGE_NAMES {"VBAT"}
#define HELM_BATTERY_VOLTAGE_SCALES {21.0f}
#define HELM_BATTERY_INPUT_CHOICES "0=VBAT"
#define HELM_BATTERY_HAS_CURRENT 1
#define HELM_BATTERY_CURRENT_SCALE 66.7f
#define HELM_HAS_CPU_TEMP 1 /* the H743's own sensor, ADC3, factory-calibrated */
#define HELM_HAS_HSE_MEASUREMENT 0 /* 8 MHz crystal, as ArduPilot and Betaflight */

/* HELM_FEATURE_*: what Helm runs on it. */
#define HELM_FEATURE_BLACKBOX 1
/* The protocol-independent telemetry table (#16), separate from the
   adapters that put it on a wire (S.Port #18, CRSF #19). */
#define HELM_FEATURE_TELEMETRY 1
#define HELM_FEATURE_TELEMETRY_SPORT 1
#define HELM_FEATURE_TELEMETRY_CRSF 1 /* wanted; needs HELM_HAS_CRSF_TX */
#define HELM_FEATURE_ATTITUDE 1 /* the estimator (#49), lib/control/attitude_task.c */
#define HELM_FEATURE_PARAMS_PERSIST 1
#define HELM_FEATURE_RADIO_CFG 1 /* settings from the radio over S.Port (#76) */

/* `dfu` jumps into the chip's USB DFU ROM bootloader
   (lib/bootloader/stm32h7.c). */
#define HELM_HAS_ROM_BOOTLOADER_JUMP 1

/* CLI over native USB (lib/shell, lib/cli, lib/usb_cdc). */
#define HELM_FEATURE_CLI 1

/* board_led_toggle() drives the "CAL" LED (lib/debug/heartbeat.c). */
#define HELM_HAS_DEBUG_LED 1

/* Watchdog (IWDG1), fed by the supervisor (#5). */
#define HELM_HAS_IWDG 1

/* Receiver protocol without a settings store, and the default of
   `input.protocol`. Exactly one must be 1. */
#define HELM_RX_DEFAULT_PROTOCOL_SBUS 1
#define HELM_RX_DEFAULT_PROTOCOL_CRSF 0

/* Ports a user can assign (#53, .docs/hardware.md): whether a port letter
   exists and which transports it can carry. HELM_HAS_SBUS_UART etc. below
   say instead that a role is wired and working. */
#define HELM_HAS_PORT_A_UART 1 /* UART1, PA9/PA10, silk `TX1 RX1` */
#define HELM_HAS_PORT_B_UART 1 /* UART2, PD5/PD6, silk `TX2 RX2`; GPS can use it */
#define HELM_HAS_PORT_C_UART 1 /* UART3, PD8/PD9, silk `TX3 RX3`; GPS default (#56) */
#define HELM_HAS_PORT_D_UART 1 /* UART4, PB9/PB8, silk `TX4 RX4` */
#define HELM_HAS_PORT_E_UART 1 /* UART6, PC6/PC7, silk `TX6 RX6`; SBUS (#8) */
#define HELM_HAS_PORT_F_UART 1 /* UART7, PE7/PE8, silk `RX7 TX7`; S.Port (#18) */
#define HELM_HAS_PORT_G_UART 1 /* UART8, PE1/PE0, silk `TX8 RX8` */
#define HELM_HAS_PORT_H_I2C 1  /* I2C1, PB6/PB7, silk `CL1 DA1` */
#define HELM_HAS_PORT_I_I2C 1  /* I2C2, PB10/PB11, silk `CL2 DA2`; onboard, carries the baro */

/* SBUS on USART6/PC7 (#8). Without it lib/rx/sbus.c reports FAILSAFE. */
#define HELM_HAS_SBUS_UART 1
/* CRSF on port A, D, E or G, whichever input.port names (#9; board.h).
   Supported, not yet tested with a receiver. input.protocol picks SBUS or
   CRSF per boot. */
#define HELM_HAS_CRSF_UART 1
/* No board_crsf_uart_write() yet: CRSF telemetry (#19) is nexus_xr only so
   far. */
#define HELM_HAS_CRSF_TX 0

/* S.Port on UART7/PE8 (#18). Gates lib/telemetry/sport.c. Separate from
   HELM_FEATURE_TELEMETRY_SPORT: "has the transport" vs "wants it". */
#define HELM_HAS_SPORT_UART 1

/* board_gps_uart_*() can bind port B or C (#56); which one, if any, is
   gps.port/gps.source at run time. Gates lib/sensors/gps.c. */
#define HELM_HAS_GPS_UART_TRANSPORT 1

/* board_ext_i2c_*() drive port H (I2C1), the external I2C bus a GPS
   module's compass hangs on (#57). Gates lib/sensors/mag.c and
   `diag i2c`. */
#define HELM_HAS_EXT_I2C 1
#define HELM_EXT_I2C_PORT 7U /* H */

/* S3-S10, from aoa-boat-controller's pin headers; S3 bench-confirmed.
   Pins and timers: board_servo.h. S1/S2 and S11/S12 aren't driven. */
#define HELM_SERVO_COUNT 8
/* Silkscreen labels, in output order. */
#define HELM_OUTPUT_NAMES {"S3", "S4", "S5", "S6", "S7", "S8", "S9", "S10"}

/* Default ports (#54-#56), so a fresh board claims what is wired. Values
   are params.h's port index (A=0) and PARAM_PORT_SOURCE_*. */
#define HELM_GPS_DEFAULT_PORT 2U /* C, UART3; B also works (#56) */
#define HELM_GPS_DEFAULT_SOURCE PARAM_PORT_SOURCE_DIRECT
#define HELM_MAG_DEFAULT_PORT HELM_EXT_I2C_PORT /* the M9N's IST8310 (#57) */
#define HELM_MAG_DEFAULT_SOURCE PARAM_PORT_SOURCE_DIRECT
#define HELM_INPUT_DEFAULT_PORT 4U /* E, UART6: SBUS (#8) */
#define HELM_INPUT_DEFAULT_SOURCE PARAM_PORT_SOURCE_DIRECT
#define HELM_TELEMETRY_DEFAULT_PORT 5U /* F, UART7: S.Port (#18) */
#define HELM_TELEMETRY_DEFAULT_SOURCE PARAM_PORT_SOURCE_DIRECT

/* Bench-only Test function (#79). Only [env:matek_h743_test] turns it on. */
#ifndef HELM_FEATURE_TEST_FUNCTION
#define HELM_FEATURE_TEST_FUNCTION 0
#endif

/* Size of the supervisor's module table (#80): 10 register today. Too small stops the
   board at boot (supervisor_register()). */
#define HELM_SUPERVISOR_MAX_MODULES 12

#endif /* HELM_BOARD_FEATURES_H */
