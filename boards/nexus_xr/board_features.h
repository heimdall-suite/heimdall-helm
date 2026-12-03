#ifndef HELM_BOARD_FEATURES_H
#define HELM_BOARD_FEATURES_H

/* nexus_xr (RadioMaster Nexus XR, STM32F722): everything 0 until the board
   is on the bench and each fact is confirmed. board.c #errors until then.
   The facts noted below come from the docs (.docs/hardware.md), not from
   the board. */
#define HELM_HAS_IMU 0
#define HELM_HAS_BARO 0
#define HELM_HAS_MAG 0
#define HELM_HAS_BLACKBOX_STORAGE 0
#define HELM_HAS_BATTERY_SENSE 0
#define HELM_HAS_CPU_TEMP 0

#define HELM_FEATURE_BLACKBOX 0
#define HELM_FEATURE_TELEMETRY 0
#define HELM_FEATURE_TELEMETRY_SPORT 0
#define HELM_FEATURE_PARAMS_PERSIST 0

#define HELM_HAS_ROM_BOOTLOADER_JUMP 0
#define HELM_FEATURE_CLI 0
#define HELM_HAS_DEBUG_LED 0
#define HELM_HAS_IWDG 0

/* The onboard ExpressLRS receiver speaks CRSF. Exactly one must be 1. */
#define HELM_RX_DEFAULT_PROTOCOL_SBUS 0
#define HELM_RX_DEFAULT_PROTOCOL_CRSF 1

/* Ports (#53), per the docs. Ports C and D share pins between transports,
   and D can also be a servo output; only one use at a time (#52, #54). */
#define HELM_HAS_PORT_A_UART 0 /* UART4 */
#define HELM_HAS_PORT_B_UART 0 /* UART6 */
#define HELM_HAS_PORT_C_UART 0 /* UART3, or I2C2 below */
#define HELM_HAS_PORT_C_I2C 0  /* I2C2 */
#define HELM_HAS_PORT_D_UART 0 /* UART1, AUX/SBUS header, or I2C1, or a servo output */
#define HELM_HAS_PORT_D_I2C 0  /* I2C1 */
#define HELM_HAS_PORT_E_UART 0 /* UART5: the onboard receiver, not a connector (`source = onboard`) */

#define HELM_HAS_SBUS_UART 0
/* The onboard ELRS receiver, on UART5: board_crsf_uart_*() comes with
   bring-up (#9). */
#define HELM_HAS_CRSF_UART 0
#define HELM_HAS_SPORT_UART 0
#define HELM_HAS_GPS_UART_TRANSPORT 0
#define HELM_HAS_EXT_I2C 0
#define HELM_SERVO_COUNT 0
#define HELM_OUTPUT_NAMES {""}

/* Default ports (#54-#56), so a fresh board claims what is wired. Values
   are params.h's port index (A=0) and PARAM_PORT_SOURCE_*. */
#define HELM_GPS_DEFAULT_PORT PARAM_PORT_UNSET
#define HELM_GPS_DEFAULT_SOURCE PARAM_PORT_SOURCE_NONE
#define HELM_MAG_DEFAULT_PORT PARAM_PORT_UNSET
#define HELM_MAG_DEFAULT_SOURCE PARAM_PORT_SOURCE_NONE
#define HELM_INPUT_DEFAULT_PORT PARAM_PORT_UNSET /* the onboard ELRS receiver, UART5 */
#define HELM_INPUT_DEFAULT_SOURCE PARAM_PORT_SOURCE_ONBOARD
#define HELM_TELEMETRY_DEFAULT_PORT PARAM_PORT_UNSET
#define HELM_TELEMETRY_DEFAULT_SOURCE PARAM_PORT_SOURCE_NONE

/* Bench-only Test function (#79). Only [env:matek_h743_test] turns it on. */
#ifndef HELM_FEATURE_TEST_FUNCTION
#define HELM_FEATURE_TEST_FUNCTION 0
#endif

/* Size of the supervisor's module table (#80): not ported yet. Too small stops the
   board at boot (supervisor_register()). */
#define HELM_SUPERVISOR_MAX_MODULES 12

#endif /* HELM_BOARD_FEATURES_H */
