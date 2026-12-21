#ifndef HELM_BOARD_MATEK_H743_H
#define HELM_BOARD_MATEK_H743_H

#include <stdbool.h>
#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"

#define HELM_BOARD_NAME "matek_h743"

/* Called once from main.c, after HAL_Init() and before the scheduler:
   reset cause, clock tree, LED. */
void board_init(void);

/* Why the chip last restarted, read and cleared in board_init() (#101):
   "watchdog", "software", "power-on", "brownout", "reset pin", ...
   board_reset_flags() is the raw register value, for diagnostics. */
const char *board_reset_cause(void);
uint32_t board_reset_flags(void);

/* The "CAL" LED, PE3, active low (aoa-boat-controller's pins_h743.h;
   Betaflight's `resource LED 1 E03` on this unit). Blinked by
   lib/debug/heartbeat.c. */
void board_led_toggle(void);

/* SBUS frame: header, 22 bytes of channels, flags, footer. Defined here
   because it is the size the board_sbus_uart_* calls hand over; sbus.c
   uses the same constant. */
#define SBUS_UART_FRAME_LEN 25

/* SBUS in: USART6 RX, PC7 ("RX6"), from Betaflight's MATEKH743 target
   (`resource SERIAL_RX 6 C07`). The board has no inverter, and the H7
   UART can invert its input (RXINV), so this does.

   DMA with idle-line detection (HAL_UARTEx_ReceiveToIdle_DMA), re-armed
   after every capture: no interrupt per byte, so other tasks and
   interrupts can't make it miss bytes. DMA1 Stream0, the only DMA user.

   `portIndex` is `input.port` (#103): only E (USART6) can do SBUS here.
   False, and nothing set up, for any other port; rx then stays in
   FAILSAFE. */
bool board_sbus_uart_init(uint8_t portIndex);

/* Copies the newest complete frame into `out` and returns true, or false
   if none arrived since the last call. A short capture (noise, a lost
   byte, starting mid-frame) is dropped here; the next capture starts after
   a real gap between frames, so sbus.c needs no byte-level resync. */
bool board_sbus_uart_take_frame(uint8_t out[SBUS_UART_FRAME_LEN]);

/* The task to notify when a frame is complete (#78). It still fetches the
   frame with board_sbus_uart_take_frame(). */
void board_sbus_uart_set_rx_task(TaskHandle_t task);

/* CRSF in (#9): a receiver's RX pin on one of the UART ports below,
   420000 baud 8N1, not inverted; the port is `input.port`. Only the RX
   pin is set up; TX stays free for CRSF telemetry (#19). Bytes go into a
   ring; the RX task is notified when the line goes idle after a burst
   (a frame). Supported, not yet tested with a receiver.

     A  USART1  RX PA10  (TX PA9)
     D  UART4   RX PB8   (TX PB9)
     E  USART6  RX PC7   (TX PC6), SBUS's port: one or the other per boot
     G  UART8   RX PE0   (TX PE1)

   B and C are left out: their interrupts belong to the GPS (#56), and F
   is S.Port's. False for any other port; rx then stays in FAILSAFE. */
bool board_crsf_uart_init(uint8_t portIndex);
bool board_crsf_uart_available(void);
uint8_t board_crsf_uart_read_byte(void);
void board_crsf_uart_set_rx_task(TaskHandle_t task);

/* S.Port: UART7 TX, PE8 ("TX7"), one wire, half duplex, 57600 baud.
   Ported from aoa-boat-controller's SportUart, which worked on this board
   (its decisions.md has the history). HAL only configures the UART; after
   that the driver uses registers. What that project learned on the bench:

   - Push-pull, not open-drain, as Betaflight. Open-drain looked
     necessary there once, but that was the measurement setup.
   - Both directions inverted: S.Port is an inverted line.
   - HAL_UART_Transmit_IT dropped bytes in back-to-back sends (logic
     analyzer). Instead, as Betaflight's serial_uart_ll.c: the TX-empty
     interrupt stays armed and empties a ring buffer, byte by byte.
   - Transmit and receive are never on together. The line goes back to
     receive on TC (the last bit has left), not TXE; earlier, Helm's own
     bytes would echo back in.

   Timing (ArduPilot's AP_Frsky_SPort.cpp): about 11.65 ms between polls
   and 1.38 ms per frame, so several ms to answer. The ISR only queues
   bytes and wakes a task, which is fast enough. */

/* The task the ISR wakes on every received byte. Call before
   board_sport_uart_init(). The ISR only fills a ring buffer; the task
   does the protocol, so FreeRTOS calls stay out of interrupts. */
void board_sport_uart_set_rx_task(TaskHandle_t task);

/* PE8 push-pull with pull-up, 57600 8N1, both inverted, half duplex,
   receive interrupt always on, priority 5. Call once, after
   board_sport_uart_set_rx_task(). `portIndex` is `telemetry.port` (#103):
   only F (UART7) can do S.Port here. False, and nothing set up, for any
   other port. */
bool board_sport_uart_init(uint8_t portIndex);

/* True if a received byte is waiting. */
bool board_sport_uart_available(void);

/* The oldest waiting byte. Only after board_sport_uart_available(). */
uint8_t board_sport_uart_read_byte(void);

/* Queues the bytes, switches the line to transmit and returns at once;
   UART7's interrupt sends them. A frame (SPORT_MAX_STUFFED_BYTES, 16)
   fits in the 32-byte ring; with a full ring this waits. */
void board_sport_uart_write(const uint8_t *data, uint8_t length);

/* IWDG1, the independent watchdog (#5, module-architecture.md "Crash
   safety"). Started once by main() right after HAL_Init() (HELM_HAS_IWDG,
   #144), so start-up is covered too; can't be stopped once on. */
void board_iwdg_init(void);

/* Feeds the watchdog. Only the supervisor calls it, after a complete
   sweep: anything else feeding it would hide a stuck supervisor. */
void board_iwdg_refresh(void);

/* ICM42688P IMU (#26): SPI1, SCK PA5, MISO PA6, MOSI PD7, chip select
   PC15 as a plain GPIO. From aoa-boat-controller's pins_h743.h, checked
   against ArduPilot's MatekH743 hwdef.dat and Betaflight's target.

   Only bytes on the bus; icm42688p.c owns the registers, so the same
   driver can run on another board's ICM42688P. */
void board_imu_spi_init(void);

/* Writes one register. False if the bus failed or timed out (#98). */
bool board_imu_spi_write_reg(uint8_t reg, uint8_t value);

/* Reads `len` bytes from `startReg` in one burst. False if the bus
   failed or timed out (#98). */
bool board_imu_spi_read_regs(uint8_t startReg, uint8_t *buf, uint8_t len);

/* I2C2: SCL PB10, SDA PB11 (#23; ArduPilot, Betaflight and
   aoa-boat-controller agree). The DPS310 baro is on it. Init may be
   called more than once. */
void board_i2c2_init(void);

/* False on NACK, bus error, arbitration loss or a timeout: a stuck bus
   costs the caller some tens of ms, then the controller is reset. */
bool board_i2c2_write_reg(uint8_t devAddr, uint8_t reg, uint8_t value);
bool board_i2c2_read_regs(uint8_t devAddr, uint8_t reg, uint8_t *buf, uint8_t len);

/* External I2C: I2C1 on port H, SCL PB6, SDA PB7, silk `CL1 DA1`
   (ArduPilot and INAV put the external compass here). External
   modules, so every transfer has a timeout: a missing or stuck module
   returns false instead of blocking (#98).

   Init sets up the bus behind port `portIndex` (A=0): false if that
   port has no external I2C (only H, HELM_EXT_I2C_PORT). May be called
   more than once. */
bool board_ext_i2c_init(uint8_t portIndex);

/* True if a device answers (ACKs) at this 7-bit address. */
bool board_ext_i2c_probe(uint8_t devAddr);

bool board_ext_i2c_write_reg(uint8_t devAddr, uint8_t reg, uint8_t value);
bool board_ext_i2c_read_regs(uint8_t devAddr, uint8_t reg, uint8_t *buf, uint8_t len);

/* Battery voltage and current (#24): ADC1, PC0 (VBAT) and PC1 (CURR),
   from the power board; ArduPilot and Betaflight agree. Raw 12-bit
   counts; battery.c does the scaling.

   ADC clock: HSI (64 MHz) / 16, about 4 MHz, slow enough that HAL leaves
   boost mode off. The voltage reading matched a 9.85 V battery
   (battery.c); the current hasn't been checked against a known load. */
void board_battery_adc_init(void);
/* index: battery.c's voltage input, 0 (VBAT) only here. */
uint16_t board_battery_adc_read_voltage_raw(uint8_t index);
uint16_t board_battery_adc_read_current_raw(void);

/* The H743's own temperature sensor (ADC3), deg C, from the two factory
   calibration points. The die, so warmer than the board. Sets ADC3 up on
   the first call; blocks about 0.3 ms. One caller at a time (the CLI).
   False if the ADC failed. */
bool board_cpu_temp_read_c(float *out);

/* GPS (#56): NMEA at 115200 8N1. gps.c resolves gps.port at start and
   passes the port index (A=0). Two ports work: B (USART2, RX PD6, TX PD5,
   Matek's "GPS1") and C (USART3, RX PD9, TX PD8, "GPS2", the default).
   TX only for `gps setup` (board_gps_uart_write()). Any other index returns false and sets nothing up; gps.c
   treats that like an unplugged module.

   A receive interrupt per byte into one ring buffer shared by both ports;
   only one is ever set up. The module is powered on demand, so it may be
   missing at boot or arrive later: then nothing arrives, and gps.c
   reports it as stale. */
bool board_gps_uart_init(uint8_t portIndex);
bool board_gps_uart_available(void);
uint8_t board_gps_uart_read_byte(void);
uint32_t board_gps_uart_dropped(void); /* bytes lost to a full ring, or 0 */
/* Sends to the module (`gps setup`), blocking. The TX pin is connected
   only while sending. False if no port is bound or it timed out. */
bool board_gps_uart_write(uint8_t const *data, uint16_t len);

#endif /* HELM_BOARD_MATEK_H743_H */
