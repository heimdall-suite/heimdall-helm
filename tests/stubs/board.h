#ifndef HELM_TEST_BOARD_H
#define HELM_TEST_BOARD_H

/* PC tests: the board calls Helm's drivers use. A test that needs one
   defines it; fake_rtos.c doesn't. */
#include <stdbool.h>
#include <stdint.h>
#include "task.h"

#define HELM_BOARD_NAME "test"

#define SBUS_UART_FRAME_LEN 25
bool board_sbus_uart_init(uint8_t portIndex);
bool board_sbus_uart_take_frame(uint8_t out[SBUS_UART_FRAME_LEN]);
void board_sbus_uart_set_rx_task(TaskHandle_t task);

bool board_crsf_uart_init(uint8_t portIndex);
bool board_crsf_uart_available(void);
uint8_t board_crsf_uart_read_byte(void);
void board_crsf_uart_set_rx_task(TaskHandle_t task);
bool board_crsf_uart_write(uint8_t const *data, uint8_t len);

void board_sport_uart_set_rx_task(TaskHandle_t task);
bool board_sport_uart_init(uint8_t portIndex);
bool board_sport_uart_available(void);
uint8_t board_sport_uart_read_byte(void);
void board_sport_uart_write(const uint8_t *data, uint8_t length);

bool board_gps_uart_init(uint8_t portIndex);
bool board_gps_uart_available(void);
uint8_t board_gps_uart_read_byte(void);
uint32_t board_gps_uart_dropped(void);
bool board_gps_uart_write(uint8_t const *data, uint16_t len);

bool board_cpu_temp_read_c(float *out);

bool board_ext_i2c_init(uint8_t portIndex);
bool board_ext_i2c_probe(uint8_t devAddr);
bool board_ext_i2c_write_reg(uint8_t devAddr, uint8_t reg, uint8_t value);
bool board_ext_i2c_read_regs(uint8_t devAddr, uint8_t reg, uint8_t *buf, uint8_t len);

#endif
