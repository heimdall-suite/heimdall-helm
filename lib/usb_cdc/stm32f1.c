#include "usb_cdc.h"
#include "stm32f1xx_hal.h"

/* Defined in src/main.c. */
extern void Error_Handler(void);

/* CLI transport for afroflight32: not native USB. The board's "USB" port is
   an onboard USB-serial converter wired to USART1 (PA9 TX, PA10 RX), as in
   aoa-boat-controller's firmware for it; PA11/PA12 (the chip's own USB
   pins) aren't connected to it, and PA11 is the OUT2 servo pad. The
   usb_cdc.h interface stays the same, so to the CLI and the PC it's just a
   serial console. 115200 8N1, as aoa-boat-controller uses it (#12, #13). */

#define RX_RING_SIZE 256U

static UART_HandleTypeDef huart1;
static uint8_t rxByte;

static uint8_t rxRing[RX_RING_SIZE];
static volatile uint32_t rxHead = 0; /* next slot the ISR writes */
static volatile uint32_t rxTail = 0; /* next slot the reader takes */

/* One interrupt per received byte. No DMA: unlike SBUS there's no fixed
   frame size to receive into. */
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart) {
    if (huart->Instance != USART1) {
        return;
    }

    /* A full ring drops the byte: losing CLI input is fine, blocking in an
       interrupt isn't. */
    uint32_t const next = (rxHead + 1U) % RX_RING_SIZE;
    if (next != rxTail) {
        rxRing[rxHead] = rxByte;
        rxHead = next;
    }

    HAL_UART_Receive_IT(&huart1, &rxByte, 1);
}

/* A parity, framing, noise or overrun error aborts HAL's interrupt
   reception, and HAL's default callback does nothing, so the CLI's input
   would stay dead. The ROM bootloader uses this same USART1 just before
   jumping here after a flash, so a leftover error at the first
   HAL_UART_Receive_IT() is a real case. Re-arm, as board.c does for SBUS
   on matek_h743. */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart) {
    if (huart->Instance != USART1) {
        return;
    }

    HAL_UART_Receive_IT(&huart1, &rxByte, 1);
}

/* Pins and interrupt for USART1: PA9/PA10, its default mapping. */
void HAL_UART_MspInit(UART_HandleTypeDef *huart) {
    if (huart->Instance != USART1) {
        return;
    }

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_USART1_CLK_ENABLE();

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_9;
    gpioInit.Mode = GPIO_MODE_AF_PP;
    gpioInit.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &gpioInit);

    gpioInit.Pin = GPIO_PIN_10;
    gpioInit.Mode = GPIO_MODE_INPUT;
    gpioInit.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOA, &gpioInit);

    /* Priority 5, the highest that may call FreeRTOS
       (configMAX_SYSCALL_INTERRUPT_PRIORITY), like every peripheral
       interrupt here. */
    HAL_NVIC_SetPriority(USART1_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(USART1_IRQn);
}

void USART1_IRQHandler(void) {
    HAL_UART_IRQHandler(&huart1);
}

void usb_cdc_init(void) {
    huart1.Instance = USART1;
    huart1.Init.BaudRate = 115200;
    huart1.Init.WordLength = UART_WORDLENGTH_8B;
    huart1.Init.StopBits = UART_STOPBITS_1;
    huart1.Init.Parity = UART_PARITY_NONE;
    huart1.Init.Mode = UART_MODE_TX_RX;
    huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    huart1.Init.OverSampling = UART_OVERSAMPLING_16;

    if (HAL_UART_Init(&huart1) != HAL_OK) {
        Error_Handler();
    }

    HAL_UART_Receive_IT(&huart1, &rxByte, 1);
}

uint32_t usb_cdc_read(uint8_t *buf, uint32_t maxLen) {
    uint32_t count = 0;
    while (count < maxLen && rxTail != rxHead) {
        buf[count] = rxRing[rxTail];
        rxTail = (rxTail + 1U) % RX_RING_SIZE;
        count++;
    }
    return count;
}

void usb_cdc_write(const uint8_t *buf, uint32_t len) {
    /* Blocking, with a timeout: fine for short console lines, not for
       anything that controls the boat. */
    HAL_UART_Transmit(&huart1, (uint8_t *)buf, (uint16_t)len, 1000);
}
