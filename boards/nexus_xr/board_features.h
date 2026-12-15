#ifndef HELM_BOARD_FEATURES_H
#define HELM_BOARD_FEATURES_H

/* nexus_xr (RadioMaster Nexus-XR, STM32F722RET6). Pins come from
   Rotorflight's RDMS-NEXUS_XR.config and INAV's NEXUSX target (board.h).
   What the bring-up confirmed on the board: .docs/hardware.md. */

/* HELM_HAS_*: what is physically on the board. */
#define HELM_HAS_IMU 1 /* ICM42688P, SPI1 */
/* Rows: the board's forward, right and down, in chip axes (#75). The case
   has no arrow: forward is the servo-header end, USB-C at the back.
   Rotorflight's CW180 (chip x and y backwards from the board, chip z up),
   not INAV's CW0. Tilt test 2026-12-03: nose up +49, nose down -44, right
   side down roll +49. */
#define HELM_IMU_CHIP_TO_BOARD {{-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}}
/* The IMU task's stack, in minimal stacks: the F7's SPI receive chain
   needs more than one once the FIFO is read (#49). */
#define HELM_IMU_STACK_MINIMALS 2
#define HELM_HAS_BARO 0 /* SPL06-001 on I2C3: no driver yet */
#define HELM_HAS_MAG 0 /* none onboard; an external one is mag.* (#57) */
#define HELM_HAS_BLACKBOX_STORAGE 1 /* W25N02KV on SPI2, #127 */
#define HELM_HAS_SPI_NAND 1         /* lib/blackbox/w25n.c, board_flash_spi() */
#define HELM_HAS_BATTERY_SENSE 1 /* ADC1 PC1, PC0, PC2: voltages only */
/* Voltage inputs, in the order battery.input counts them, with the
   divider ratio (volts in per volt at the pin). Ratios are Rotorflight's
   scale / divider for this board (its dump: vbec 1216/196, vbat 2532/102,
   vbus 850/274). BEC: the servo rail's + (a receiver pack or the ESC's
   BEC). EXT-V: the side connector, 3.6-70 V. BUS: the board's own 5 V. */
#define HELM_BATTERY_VOLTAGE_COUNT 3
#define HELM_BATTERY_VOLTAGE_NAMES {"BEC", "EXT-V", "BUS"}
#define HELM_BATTERY_VOLTAGE_SCALES {6.2041f, 24.8235f, 3.1022f}
#define HELM_BATTERY_INPUT_CHOICES "0=BEC,1=EXT-V,2=BUS"
#define HELM_BATTERY_HAS_CURRENT 0
#define HELM_HAS_CPU_TEMP 1 /* the F722's own sensor, ADC1, factory-calibrated */
#define HELM_HAS_HSE_MEASUREMENT 1 /* board_hse_measured_khz(), `diag clock` */

/* HELM_FEATURE_*: what Helm runs on it. */
#define HELM_FEATURE_BLACKBOX 1 /* lib/blackbox/blackbox.c, #43 */
#define HELM_FEATURE_TELEMETRY 1
#define HELM_FEATURE_TELEMETRY_SPORT 0
#define HELM_FEATURE_TELEMETRY_CRSF 1 /* to the built-in receiver, #19 */
#define HELM_FEATURE_ATTITUDE 1 /* the estimator (#49), lib/control/attitude_task.c */
#define HELM_FEATURE_PARAMS_PERSIST 1 /* lib/params/stm32f7.c, sector 7 */
#define HELM_FEATURE_RADIO_CFG 1 /* settings from the radio over CRSF (#76) */

#define HELM_HAS_ROM_BOOTLOADER_JUMP 1 /* `dfu`; the FC button is the fallback */
#define HELM_FEATURE_CLI 1             /* USB CDC */
#define HELM_HAS_DEBUG_LED 1           /* LED 1, PC10 */
#define HELM_HAS_IWDG 1

/* The onboard ExpressLRS receiver speaks CRSF. Exactly one must be 1. */
#define HELM_RX_DEFAULT_PROTOCOL_SBUS 0
#define HELM_RX_DEFAULT_PROTOCOL_CRSF 1

/* Ports (#53). A, B and C carry TX and RX the other way round from the
   chip's own UART pins, so board.c swaps them (board_gps_uart_init()). C
   and D share pins between transports, and D can also be a servo
   output. */
#define HELM_HAS_PORT_A_UART 1 /* UART4, PA0/PA1 */
#define HELM_HAS_PORT_B_UART 1 /* UART6, PC6/PC7 */
#define HELM_HAS_PORT_C_UART 1 /* UART3, PB10/PB11, or I2C2 below */
#define HELM_HAS_PORT_C_I2C 1  /* I2C2, SCL PB10 (the UART3 RX pad), SDA PB11 */
#define HELM_HAS_PORT_D_UART 1 /* UART1, PB6/PB7, case "AUX"/"SBUS", or I2C1 */
#define HELM_HAS_PORT_D_I2C 1  /* I2C1 */
#define HELM_HAS_PORT_E_UART 1 /* UART5: the onboard receiver, not a connector */
/* UART2 RX PA3, case "TLM". Rotorflight leaves TX (PA2) unassigned, so
   receive only. */
#define HELM_HAS_PORT_F_UART 1

#define HELM_HAS_SBUS_UART 0
/* The onboard ELRS receiver, on port E (UART5 RX PD2), powered via PC8. */
#define HELM_HAS_CRSF_UART 1
/* board_crsf_uart_write(): UART5 TX PC12 to the receiver, for CRSF
   telemetry (#19). Two wires, so sending never waits for the receiver. */
#define HELM_HAS_CRSF_TX 1
#define HELM_HAS_SPORT_UART 0
/* GPS on port A, B or C; an external compass on C or D (board.h). */
#define HELM_HAS_GPS_UART_TRANSPORT 1
#define HELM_HAS_EXT_I2C 1

/* S1-S3, TAIL, ESC: case labels (INAV's target). Pins: board_servo.h. */
#define HELM_SERVO_COUNT 5
#define HELM_OUTPUT_NAMES {"S1", "S2", "S3", "TAIL", "ESC"}

/* Default ports (#54-#56), so a fresh board claims what is wired. Values
   are params.h's port index (A=0) and PARAM_PORT_SOURCE_*. */
#define HELM_GPS_DEFAULT_PORT 1U /* B, UART6: the M9N's serial */
#define HELM_GPS_DEFAULT_SOURCE PARAM_PORT_SOURCE_DIRECT
#define HELM_MAG_DEFAULT_PORT 2U /* C, I2C2: the M9N's IST8310 */
#define HELM_MAG_DEFAULT_SOURCE PARAM_PORT_SOURCE_DIRECT
#define HELM_INPUT_DEFAULT_PORT 4U /* E, UART5: the onboard ELRS receiver */
#define HELM_INPUT_DEFAULT_SOURCE PARAM_PORT_SOURCE_ONBOARD
#define HELM_TELEMETRY_DEFAULT_PORT PARAM_PORT_UNSET
#define HELM_TELEMETRY_DEFAULT_SOURCE PARAM_PORT_SOURCE_NONE

/* Bench-only Test function (#79). Only [env:matek_h743_test] turns it on. */
#ifndef HELM_FEATURE_TEST_FUNCTION
#define HELM_FEATURE_TEST_FUNCTION 0
#endif

/* Size of the supervisor's module table (#80). Too small stops the board
   at boot (supervisor_register()). */
#define HELM_SUPERVISOR_MAX_MODULES 12

#endif /* HELM_BOARD_FEATURES_H */
