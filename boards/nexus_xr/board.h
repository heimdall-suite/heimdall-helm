#ifndef HELM_BOARD_NEXUS_XR_H
#define HELM_BOARD_NEXUS_XR_H

#include <stdbool.h>
#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"

#define HELM_BOARD_NAME "nexus_xr"

/* RadioMaster Nexus-XR: STM32F722RET6, ICM42688P IMU, SPL06-001 baro,
   W25N02KVZEIR flash, servo header, ports A/B/C, and on the XR an
   ExpressLRS receiver (ESP32, two SX1281) on UART5.

   Pins, timers and buses come from Rotorflight's RDMS-NEXUS_XR.config,
   the board's own reference design, and INAV's NEXUSX target where they
   agree. None of it is confirmed on the board yet; the comments say
   where the two sources disagree. */
void board_init(void);

/* Why the chip last restarted, read and cleared in board_init() (#101). */
const char *board_reset_cause(void);
uint32_t board_reset_flags(void);

/* The crystal (HSE), measured against the internal 16 MHz oscillator in
   board_init(), in kHz; 0 if it didn't start. The firmware assumes
   8 MHz (HSE_VALUE): with anything else the board runs on the internal
   oscillator instead, slower and with USB less reliable, and
   board_clock_on_hse() is false. For `diag clock`. */
uint32_t board_hse_measured_khz(void);
/* How many measurements that took: more than 1 after a cold start. */
uint32_t board_hse_measure_tries(void);
bool board_clock_on_hse(void);

/* LED 1, PC10 (Rotorflight and INAV agree). Active level unconfirmed. */
void board_led_toggle(void);

/* CRSF in (#9): UART5 RX PD2, the built-in ELRS receiver (Rotorflight and
   INAV agree; TX is PC12). 420000 baud 8N1, not inverted. The receiver is
   powered through PC8, which board_init() switches on (Rotorflight's
   PINIO 1, inverted: high when idle). Only port E is the receiver's;
   any other portIndex returns false. */
bool board_crsf_uart_init(uint8_t portIndex);
bool board_crsf_uart_available(void);
uint8_t board_crsf_uart_read_byte(void);
void board_crsf_uart_set_rx_task(TaskHandle_t task);

/* Telemetry to the receiver on TX PC12 (#19). Waits while the bytes go
   out, about 24 us each. False if board_crsf_uart_init() didn't bind. */
bool board_crsf_uart_write(uint8_t const *data, uint8_t len);

/* Voltages on ADC1 (battery.c): index 0 BEC (PC1, the servo rail),
   1 EXT-V (PC0), 2 BUS (PC2), as board_features.h names them. Raw 12-bit
   counts; battery.c scales them. No current sensor. */
void board_battery_adc_init(void);
uint16_t board_battery_adc_read_voltage_raw(uint8_t index);

/* The F722's own temperature sensor, also on ADC1, deg C, from the two
   factory calibration points. The die, so warmer than the board. Takes
   turns with the voltages; blocks about 0.1 ms. False if the ADC failed
   or stayed busy. */
bool board_cpu_temp_read_c(float *out);

/* ICM42688P on SPI1: SCK PA5, MISO PA6, MOSI PA7, CS PA4 (both sources
   agree). Only bytes on the bus; icm42688p.c owns the registers. */
void board_imu_spi_init(void);
bool board_imu_spi_write_reg(uint8_t reg, uint8_t value);
bool board_imu_spi_read_regs(uint8_t startReg, uint8_t *buf, uint8_t len);

/* W25N02KV SPI NAND on SPI2: SCK PB13, MISO PB14, MOSI PB15, CS PB12
   (Rotorflight: FLASH_CS 1 B12, flash_spi_bus = 2). One transaction with
   CS held low: cmdLen bytes of cmd, then len bytes sent from tx or, if
   tx is NULL, received into rx. w25n.c owns the commands. Init is
   idempotent. */
void board_flash_spi_init(void);
bool board_flash_spi(uint8_t const *cmd, uint8_t cmdLen, uint8_t const *tx, uint8_t *rx, uint16_t len);

/* GPS (#56): NMEA at 115200 8N1 on port A (UART4), B (UART6) or C
   (UART3); gps.c passes gps.port's index (A=0). Any other index returns
   false and sets nothing up, which gps.c treats like an unplugged module.
   The ports carry TX and RX the other way round from the chip's own
   mapping (Rotorflight: TX A01/C07/B11, RX A00/C06/B10; INAV's pin
   order agrees), so the UART runs with TX and RX swapped. TX is
   connected only while `gps setup` sends (board_gps_uart_write()), as on
   matek_h743. */
bool board_gps_uart_init(uint8_t portIndex);
bool board_gps_uart_available(void);
uint8_t board_gps_uart_read_byte(void);
uint32_t board_gps_uart_dropped(void); /* bytes lost to a full ring, or 0 */
bool board_gps_uart_write(uint8_t const *data, uint16_t len);

/* External I2C (#57) on port C (I2C2, SCL PB10, SDA PB11) or D (I2C1,
   SCL PB6 "AUX", SDA PB7 "SBUS"). On C, SCL is the pad UART3 uses as RX
   and SDA the TX pad: I2C can't swap its pins as the UARTs do. Every
   transfer has a timeout (#98). Init sets up the bus behind `portIndex`
   (A=0), false for any other port; called again with the same port it
   does nothing. */
bool board_ext_i2c_init(uint8_t portIndex);
bool board_ext_i2c_probe(uint8_t devAddr);
bool board_ext_i2c_write_reg(uint8_t devAddr, uint8_t reg, uint8_t value);
bool board_ext_i2c_read_regs(uint8_t devAddr, uint8_t reg, uint8_t *buf, uint8_t len);

/* IWDG (#5). Started by main() right after HAL_Init() (#144); can't be
   stopped once on. */
void board_iwdg_init(void);
void board_iwdg_refresh(void);

#endif /* HELM_BOARD_NEXUS_XR_H */
