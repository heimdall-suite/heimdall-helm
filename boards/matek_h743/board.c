#include "board.h"
#include "board_features.h"
#include "stm32h7xx_hal.h"
#include "stm32h7xx_ll_usart.h"
#include <stdbool.h>
#include <string.h>

/* In src/main.c. */
extern void Error_Handler(void);

/* Clock tree: 8 MHz HSE, PLL1 to 400 MHz, HCLK sysclk/2, APB1-4 HCLK/2:
   the most VOS1 allows on every silicon revision (#95).

   From aoa-boat-controller's clock_config.cpp:
   - 8 MHz HSE, as ArduPilot (OSCILLATOR_HZ) and Betaflight (HSE_VALUE).
   - HSI48 synced by CRS to USB, Betaflight's values.
   - M=1, N=50, P=1 are our own arithmetic for 8 MHz, checked on the bench
     (#95). Check RM0433 on other silicon. */
static void system_clock_config(void) {
    HAL_PWREx_ConfigSupply(PWR_LDO_SUPPLY);

    /* The voltage macro writes to SYSCFG, which is off after reset: the
       write is lost without this (#95). */
    __HAL_RCC_SYSCFG_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
    while (!__HAL_PWR_GET_FLAG(PWR_FLAG_VOSRDY)) {
        /* wait for the regulator to settle at the new voltage scale */
    }

    RCC_OscInitTypeDef oscInit = {0};
    oscInit.OscillatorType = RCC_OSCILLATORTYPE_HSE | RCC_OSCILLATORTYPE_HSI48;
    oscInit.HSEState = RCC_HSE_ON;
    oscInit.HSI48State = RCC_HSI48_ON;

    oscInit.PLL.PLLState = RCC_PLL_ON;
    oscInit.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    oscInit.PLL.PLLM = 1;
    oscInit.PLL.PLLN = 50;
    oscInit.PLL.PLLP = 1;
    oscInit.PLL.PLLQ = 2;
    oscInit.PLL.PLLR = 2;
    oscInit.PLL.PLLRGE = RCC_PLL1VCIRANGE_3;
    oscInit.PLL.PLLVCOSEL = RCC_PLL1VCOWIDE;
    oscInit.PLL.PLLFRACN = 0;
    if (HAL_RCC_OscConfig(&oscInit) != HAL_OK) {
        Error_Handler();
    }

    RCC_ClkInitTypeDef clkInit = {0};
    clkInit.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 |
                         RCC_CLOCKTYPE_PCLK2 | RCC_CLOCKTYPE_D3PCLK1 | RCC_CLOCKTYPE_D1PCLK1;
    clkInit.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clkInit.SYSCLKDivider = RCC_SYSCLK_DIV1;
    clkInit.AHBCLKDivider = RCC_HCLK_DIV2;
    clkInit.APB3CLKDivider = RCC_APB3_DIV2;
    clkInit.APB1CLKDivider = RCC_APB1_DIV2;
    clkInit.APB2CLKDivider = RCC_APB2_DIV2;
    clkInit.APB4CLKDivider = RCC_APB4_DIV2;
    if (HAL_RCC_ClockConfig(&clkInit, FLASH_LATENCY_2) != HAL_OK) {
        Error_Handler();
    }

    RCC_PeriphCLKInitTypeDef periphClkInit = {0};
    periphClkInit.PeriphClockSelection = RCC_PERIPHCLK_USB;
    periphClkInit.UsbClockSelection = RCC_USBCLKSOURCE_HSI48;
    if (HAL_RCCEx_PeriphCLKConfig(&periphClkInit) != HAL_OK) {
        Error_Handler();
    }

    RCC_CRSInitTypeDef crsInit = {0};
    crsInit.Prescaler = RCC_CRS_SYNC_DIV1;
    crsInit.Source = RCC_CRS_SYNC_SOURCE_USB2;
    crsInit.Polarity = RCC_CRS_SYNC_POLARITY_RISING;
    crsInit.ReloadValue = __HAL_RCC_CRS_RELOADVALUE_CALCULATE(48000000, 1000);
    crsInit.ErrorLimitValue = 34;
    crsInit.HSI48CalibrationValue = RCC_CRS_HSI48CALIBRATION_DEFAULT;
    HAL_RCCEx_CRSConfig(&crsInit);
}

static void led_init(void) {
    __HAL_RCC_GPIOE_CLK_ENABLE();

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_3;
    gpioInit.Mode = GPIO_MODE_OUTPUT_PP;
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOE, &gpioInit);

    /* active-low: start off */
    HAL_GPIO_WritePin(GPIOE, GPIO_PIN_3, GPIO_PIN_SET);
}

void board_led_toggle(void) {
    HAL_GPIO_TogglePin(GPIOE, GPIO_PIN_3);
}

/* SBUS: see board_sbus_uart_init() in board.h. */

/* The UART CRSF uses, if any (board_crsf_uart_init()). USART6 is SBUS's
   or CRSF's, never both in one boot. */
static USART_TypeDef *crsfUart;

static UART_HandleTypeDef sbusUart;
static DMA_HandleTypeDef sbusUartDma;

static uint8_t sbusCaptureBuf[SBUS_UART_FRAME_LEN];
static uint8_t sbusLatestFrame[SBUS_UART_FRAME_LEN];
static volatile bool sbusFrameReady = false;

static TaskHandle_t sbusRxTask;

void board_sbus_uart_set_rx_task(TaskHandle_t task) {
    sbusRxTask = task;
}

/* Starts one capture: up to a frame, ending early on an idle line. HAL
   captures once per call. Returns HAL_BUSY, harmlessly, if one is
   already running. */
static void sbus_uart_rearm(void) {
    HAL_UARTEx_ReceiveToIdle_DMA(&sbusUart, sbusCaptureBuf, SBUS_UART_FRAME_LEN);
}

/* HAL callback, also called at half a transfer, in the middle of every
   frame: RxEventType tells that apart from a finished capture (idle or
   full). */
void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t size) {
    if (huart->Instance != USART6 || huart->RxEventType == HAL_UART_RXEVENT_HT) {
        return;
    }

    if (size == SBUS_UART_FRAME_LEN) {
        memcpy(sbusLatestFrame, sbusCaptureBuf, SBUS_UART_FRAME_LEN);
        sbusFrameReady = true;
        if (sbusRxTask != NULL) {
            BaseType_t higherPriorityTaskWoken = pdFALSE;
            vTaskNotifyGiveFromISR(sbusRxTask, &higherPriorityTaskWoken);
            portYIELD_FROM_ISR(higherPriorityTaskWoken);
        }
    }
    /* A short capture is dropped (board.h). */

    sbus_uart_rearm();
}

/* HAL callback on a parity, framing, noise or overrun error. With DMA,
   HAL stops the reception on any of these, and the default callback does
   nothing: one error (noise on PC7 with the receiver unplugged) stopped
   SBUS for good, even after the receiver came back. Found on the bench.
   Starting the next capture is enough. */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart) {
    if (huart->Instance != USART6) {
        return;
    }

    sbus_uart_rearm();
}

/* HAL callback from HAL_UART_Init()/HAL_HalfDuplex_Init(): pins, clock,
   DMA and interrupt. UART7 (S.Port) and USART6 (SBUS) here; the GPS ports
   set up their own. */
void HAL_UART_MspInit(UART_HandleTypeDef *huart) {
    if (huart->Instance == UART7) {
        /* S.Port, PE8. No DMA: UART7_IRQHandler sends and receives
           byte by byte. */
        __HAL_RCC_GPIOE_CLK_ENABLE();
        __HAL_RCC_UART7_CLK_ENABLE();

        GPIO_InitTypeDef gpioInit = {0};
        gpioInit.Pin = GPIO_PIN_8;
        gpioInit.Mode = GPIO_MODE_AF_PP;
        gpioInit.Pull = GPIO_PULLUP;
        gpioInit.Speed = GPIO_SPEED_FREQ_HIGH;
        gpioInit.Alternate = GPIO_AF7_UART7;
        HAL_GPIO_Init(GPIOE, &gpioInit);

        HAL_NVIC_SetPriority(UART7_IRQn, 5, 0);
        HAL_NVIC_EnableIRQ(UART7_IRQn);
        return;
    }

    if (huart->Instance != USART6 || crsfUart == USART6) {
        return;
    }

    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_USART6_CLK_ENABLE();
    __HAL_RCC_DMA1_CLK_ENABLE();

    /* PC7, receive only: TX (PC6) stays free. */
    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_7;
    gpioInit.Mode = GPIO_MODE_AF_PP;
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    gpioInit.Alternate = GPIO_AF7_USART6;
    HAL_GPIO_Init(GPIOC, &gpioInit);

    /* DMA1 Stream0, the first free stream. The USART6 RX request number is
       fixed by the chip. */
    sbusUartDma.Instance = DMA1_Stream0;
    sbusUartDma.Init.Request = DMA_REQUEST_USART6_RX;
    sbusUartDma.Init.Direction = DMA_PERIPH_TO_MEMORY;
    sbusUartDma.Init.PeriphInc = DMA_PINC_DISABLE;
    sbusUartDma.Init.MemInc = DMA_MINC_ENABLE;
    sbusUartDma.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    sbusUartDma.Init.MemDataAlignment = DMA_MDATAALIGN_BYTE;
    sbusUartDma.Init.Mode = DMA_NORMAL;
    sbusUartDma.Init.Priority = DMA_PRIORITY_MEDIUM;
    sbusUartDma.Init.FIFOMode = DMA_FIFOMODE_DISABLE;
    if (HAL_DMA_Init(&sbusUartDma) != HAL_OK) {
        Error_Handler();
    }
    __HAL_LINKDMA(huart, hdmarx, sbusUartDma);

    /* Priority 5 for every peripheral interrupt, as USB: the highest
       (lowest number) that may call FreeRTOS from an ISR
       (configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY). The receive callback
       notifies the rx task from this interrupt. */
    HAL_NVIC_SetPriority(DMA1_Stream0_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(DMA1_Stream0_IRQn);
    HAL_NVIC_SetPriority(USART6_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(USART6_IRQn);
}

/* Replace the startup file's default handlers. */
void DMA1_Stream0_IRQHandler(void) {
    HAL_DMA_IRQHandler(&sbusUartDma);
}

static void crsf_uart_irq(USART_TypeDef *uart);

void USART6_IRQHandler(void) {
    if (crsfUart == USART6) {
        crsf_uart_irq(USART6);
    } else {
        HAL_UART_IRQHandler(&sbusUart);
    }
}

/* Port letters as `input.port` / `telemetry.port` count them (A = 0). */
#define SBUS_PORT_INDEX 4U  /* E, USART6 */
#define SPORT_PORT_INDEX 5U /* F, UART7 */

bool board_sbus_uart_init(uint8_t portIndex) {
    if (portIndex != SBUS_PORT_INDEX) {
        return false;
    }
    sbusUart.Instance = USART6;
    sbusUart.Init.BaudRate = 100000;
    /* SBUS is 8E2. STM32 counts the parity bit in the word length: 8 data
       bits plus parity is 9B. */
    sbusUart.Init.WordLength = UART_WORDLENGTH_9B;
    sbusUart.Init.StopBits = UART_STOPBITS_2;
    sbusUart.Init.Parity = UART_PARITY_EVEN;
    sbusUart.Init.Mode = UART_MODE_RX;
    sbusUart.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    sbusUart.Init.OverSampling = UART_OVERSAMPLING_16;
    sbusUart.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
    sbusUart.Init.ClockPrescaler = UART_PRESCALER_DIV1;
    /* Inverted line, no inverter on the board. */
    sbusUart.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_RXINVERT_INIT;
    sbusUart.AdvancedInit.RxPinLevelInvert = UART_ADVFEATURE_RXINV_ENABLE;

    if (HAL_UART_Init(&sbusUart) != HAL_OK) {
        Error_Handler();
    }

    sbus_uart_rearm();
    return true;
}

bool board_sbus_uart_take_frame(uint8_t out[SBUS_UART_FRAME_LEN]) {
    if (!sbusFrameReady) {
        return false;
    }

    /* Short critical section: the callback writes these from the
       interrupt. */
    __disable_irq();
    memcpy(out, sbusLatestFrame, SBUS_UART_FRAME_LEN);
    sbusFrameReady = false;
    __enable_irq();

    return true;
}

/* S.Port: see board.h. */

#define SPORT_UART_RING_SIZE 32

static volatile uint8_t sportRxBuf[SPORT_UART_RING_SIZE];
static volatile uint8_t sportRxHead;
static volatile uint8_t sportRxTail;

static volatile uint8_t sportTxBuf[SPORT_UART_RING_SIZE];
static volatile uint8_t sportTxHead;
static volatile uint8_t sportTxTail;

static TaskHandle_t sportRxTask;

/* Receive only: listening. */
static void sport_uart_enable_receive(void) {
    CLEAR_BIT(UART7->CR1, USART_CR1_TE | USART_CR1_RE);
    SET_BIT(UART7->CR1, USART_CR1_RE);
}

/* Transmit only: driving the line. */
static void sport_uart_enable_transmit(void) {
    CLEAR_BIT(UART7->CR1, USART_CR1_TE | USART_CR1_RE);
    SET_BIT(UART7->CR1, USART_CR1_TE);
}

void board_sport_uart_set_rx_task(TaskHandle_t task) {
    sportRxTask = task;
}

bool board_sport_uart_init(uint8_t portIndex) {
    if (portIndex != SPORT_PORT_INDEX) {
        return false;
    }
    /* HAL only for setup: it computes the baud rate from the real clock
       and calls HAL_UART_MspInit(). LL's init functions would need
       USE_FULL_LL_DRIVER. After this, registers only; the LL macros used
       below don't need it. */
    UART_HandleTypeDef sportUart = {0};
    sportUart.Instance = UART7;
    sportUart.Init.BaudRate = 57600; /* S.Port's fixed rate */
    sportUart.Init.WordLength = UART_WORDLENGTH_8B;
    sportUart.Init.StopBits = UART_STOPBITS_1;
    sportUart.Init.Parity = UART_PARITY_NONE;
    sportUart.Init.Mode = UART_MODE_TX_RX;
    sportUart.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    sportUart.Init.OverSampling = UART_OVERSAMPLING_16;
    sportUart.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
    sportUart.Init.ClockPrescaler = UART_PRESCALER_DIV1;
    /* Inverted both ways: S.Port is an inverted line. */
    sportUart.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_TXINVERT_INIT | UART_ADVFEATURE_RXINVERT_INIT;
    sportUart.AdvancedInit.TxPinLevelInvert = UART_ADVFEATURE_TXINV_ENABLE;
    sportUart.AdvancedInit.RxPinLevelInvert = UART_ADVFEATURE_RXINV_ENABLE;

    if (HAL_HalfDuplex_Init(&sportUart) != HAL_OK) {
        Error_Handler();
    }

    /* No overrun error: on this slow bus a late reader just keeps the
       newest bytes. As the reference driver. */
    LL_USART_DisableOverrunDetect(UART7);

    /* Start listening. From here on only these two functions change
       TE/RE, never HAL. */
    sport_uart_enable_receive();

    /* Receive interrupt always on: finding polls needs every byte. The
       transmit interrupts are only on during a send. */
    LL_USART_EnableIT_RXNE(UART7);
    return true;
}

bool board_sport_uart_available(void) {
    return sportRxHead != sportRxTail;
}

uint8_t board_sport_uart_read_byte(void) {
    uint8_t const b = sportRxBuf[sportRxTail];
    sportRxTail = (uint8_t)((sportRxTail + 1) % SPORT_UART_RING_SIZE);
    return b;
}

void board_sport_uart_write(const uint8_t *data, uint8_t length) {
    for (uint8_t i = 0; i < length; i++) {
        uint8_t const nextHead = (uint8_t)((sportTxHead + 1) % SPORT_UART_RING_SIZE);
        while (nextHead == sportTxTail) {
            /* Full: wait for the ISR. A frame is half the ring, so this
               shouldn't happen. */
        }
        sportTxBuf[sportTxHead] = data[i];
        sportTxHead = nextHead;
    }

    /* Transmit mode first, then the interrupt that feeds it. The ISR
       goes back to listening on TC (board.h). */
    sport_uart_enable_transmit();
    LL_USART_EnableIT_TXE(UART7);
}

void UART7_IRQHandler(void) {
    BaseType_t higherPriorityTaskWoken = pdFALSE;

    /* RX: store the byte and wake the task. A full buffer drops the new
       byte; the task empties it every time it runs. */
    if (LL_USART_IsActiveFlag_RXNE(UART7)) {
        uint8_t const b = (uint8_t)UART7->RDR;
        uint8_t const nextHead = (uint8_t)((sportRxHead + 1) % SPORT_UART_RING_SIZE);
        if (nextHead != sportRxTail) {
            sportRxBuf[sportRxHead] = b;
            sportRxHead = nextHead;
        }
        if (sportRxTask != NULL) {
            vTaskNotifyGiveFromISR(sportRxTask, &higherPriorityTaskWoken);
        }
    }

    /* TX: while the TX-empty interrupt is on, send the next byte; when
       the ring is empty, swap it for the transfer-complete interrupt. */
    if (LL_USART_IsEnabledIT_TXE(UART7) && LL_USART_IsActiveFlag_TXE(UART7)) {
        if (sportTxTail == sportTxHead) {
            /* The last byte is still going out; TC says when it's gone. */
            LL_USART_DisableIT_TXE(UART7);
            SET_BIT(UART7->CR1, USART_CR1_TCIE);
        } else {
            UART7->TDR = sportTxBuf[sportTxTail];
            sportTxTail = (uint8_t)((sportTxTail + 1) % SPORT_UART_RING_SIZE);
        }
    }

    /* Sent: back to listening. Only once TCIE is on, never on an
       old TC flag. */
    if ((UART7->CR1 & USART_CR1_TCIE) && LL_USART_IsActiveFlag_TC(UART7)) {
        LL_USART_ClearFlag_TC(UART7);
        CLEAR_BIT(UART7->CR1, USART_CR1_TCIE);
        sport_uart_enable_receive();
    }

    portYIELD_FROM_ISR(higherPriorityTaskWoken);
}

/* IWDG1 (#5) runs on LSI, which HAL_IWDG_Init starts itself.

   LSI 32 kHz nominal / 32 = 1 ms per count; reload 249 gives about 250 ms,
   25 supervisor sweeps (10 ms), so scheduling jitter can't trip it and a
   stuck supervisor resets well within a second. LSI varies a lot with
   temperature (RM0433); not measured on this board. */
static IWDG_HandleTypeDef iwdg;

void board_iwdg_init(void) {
    iwdg.Instance = IWDG1;
    iwdg.Init.Prescaler = IWDG_PRESCALER_32;
    iwdg.Init.Reload = 249;
    iwdg.Init.Window = IWDG_WINDOW_DISABLE;
    if (HAL_IWDG_Init(&iwdg) != HAL_OK) {
        Error_Handler();
    }
}

void board_iwdg_refresh(void) {
    HAL_IWDG_Refresh(&iwdg);
}

/* IMU SPI: see board_imu_spi_init() in board.h. Blocking transfers: a
   few per 20 ms IMU cycle. */

static SPI_HandleTypeDef imuSpi;

static void imu_spi_cs_low(void) {
    HAL_GPIO_WritePin(GPIOC, GPIO_PIN_15, GPIO_PIN_RESET);
}

static void imu_spi_cs_high(void) {
    HAL_GPIO_WritePin(GPIOC, GPIO_PIN_15, GPIO_PIN_SET);
}

void board_imu_spi_init(void) {
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_SPI1_CLK_ENABLE();

    /* SCK PA5, MISO PA6: AF5, as in CubeMX's H750 projects with the same
       pins. */
    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_5 | GPIO_PIN_6;
    gpioInit.Mode = GPIO_MODE_AF_PP;
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Speed = GPIO_SPEED_FREQ_HIGH;
    gpioInit.Alternate = GPIO_AF5_SPI1;
    HAL_GPIO_Init(GPIOA, &gpioInit);

    /* MOSI PD7, also AF5. */
    gpioInit.Pin = GPIO_PIN_7;
    HAL_GPIO_Init(GPIOD, &gpioInit);

    /* Chip select PC15 as a GPIO: it frames every register transfer. */
    gpioInit.Pin = GPIO_PIN_15;
    gpioInit.Mode = GPIO_MODE_OUTPUT_PP;
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOC, &gpioInit);
    imu_spi_cs_high(); /* idle high */

    /* SPI1 runs on PLL1Q (the reset choice): 400 MHz / 2 = 200 MHz, / 16
       = 12.5 MHz, below the ICM42688P's 24 MHz. Our own arithmetic; SCK
       hasn't been measured. The FIFO read moves about 1.4 KB every 20 ms
       at 4 kHz (#43): 0.9 ms at this rate. The first setting's 781 kHz
       took longer than IMU_SPI_TIMEOUT_MS (#49). */
    imuSpi.Instance = SPI1;
    imuSpi.Init.Mode = SPI_MODE_MASTER;
    imuSpi.Init.Direction = SPI_DIRECTION_2LINES;
    imuSpi.Init.DataSize = SPI_DATASIZE_8BIT;
    imuSpi.Init.CLKPolarity = SPI_POLARITY_LOW;  /* Mode 0 -- ICM42688P requirement */
    imuSpi.Init.CLKPhase = SPI_PHASE_1EDGE;      /* Mode 0 */
    imuSpi.Init.NSS = SPI_NSS_SOFT;
    imuSpi.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_16;
    imuSpi.Init.FirstBit = SPI_FIRSTBIT_MSB;
    imuSpi.Init.TIMode = SPI_TIMODE_DISABLE;
    imuSpi.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
    imuSpi.Init.NSSPMode = SPI_NSS_PULSE_DISABLE;
    if (HAL_SPI_Init(&imuSpi) != HAL_OK) {
        Error_Handler();
    }
}

/* A 15-byte read takes about 0.15 ms at this clock. */
#define IMU_SPI_TIMEOUT_MS 2U

bool board_imu_spi_write_reg(uint8_t reg, uint8_t value) {
    uint8_t const txBuf[2] = {(uint8_t)(reg & 0x7F), value}; /* MSB clear = write */

    imu_spi_cs_low();
    bool const ok = HAL_SPI_Transmit(&imuSpi, (uint8_t *)txBuf, sizeof(txBuf), IMU_SPI_TIMEOUT_MS) == HAL_OK;
    imu_spi_cs_high();
    return ok;
}

/* The H7's SPI clocks a whole receive by itself, and SPI1's RX FIFO holds
   16 bytes: 20 us at this clock. A task or interrupt taking longer than
   that in the middle of a longer read overflows it, and the read fails
   (#49: one 240-byte FIFO read in 75 did). So at most 16 bytes per
   receive, with CS held low: between them the clock stops, and the chip
   just waits. */
#define IMU_SPI_RX_FIFO_BYTES 16U

bool board_imu_spi_read_regs(uint8_t startReg, uint8_t *buf, uint8_t len) {
    uint8_t const addr = (uint8_t)(startReg | 0x80); /* MSB set = read */

    imu_spi_cs_low();
    bool ok = HAL_SPI_Transmit(&imuSpi, (uint8_t *)&addr, 1, IMU_SPI_TIMEOUT_MS) == HAL_OK;
    for (uint8_t done = 0U; ok && done < len;) {
        uint8_t const n = (uint8_t)(len - done < IMU_SPI_RX_FIFO_BYTES ? len - done : IMU_SPI_RX_FIFO_BYTES);
        ok = HAL_SPI_Receive(&imuSpi, &buf[done], n, IMU_SPI_TIMEOUT_MS) == HAL_OK;
        done = (uint8_t)(done + n);
    }
    imu_spi_cs_high();
    return ok;
}

/* I2C2, AF4: see board.h. Only the baro uses it.

   H7 takes a raw TIMINGR word. Computed with Betaflight's
   bus_i2c_timing.c (the formula CubeMX uses) for this kernel clock: APB1
   (the reset choice), 100 MHz. 0x20C71435 is 400 kHz with no digital
   filter, as Betaflight. */
#define I2C2_TIMING_100MHZ_400KHZ 0x20C71435U

static I2C_HandleTypeDef baroI2c;
static bool baroI2cInitialized = false;

void board_i2c2_init(void) {
    if (baroI2cInitialized) {
        return;
    }

    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_I2C2_CLK_ENABLE();

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_10 | GPIO_PIN_11;
    gpioInit.Mode = GPIO_MODE_AF_OD; /* open-drain -- wired-AND I2C bus */
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    gpioInit.Alternate = GPIO_AF4_I2C2;
    HAL_GPIO_Init(GPIOB, &gpioInit);

    baroI2c.Instance = I2C2;
    baroI2c.Init.Timing = I2C2_TIMING_100MHZ_400KHZ;
    baroI2c.Init.OwnAddress1 = 0;
    baroI2c.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
    baroI2c.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
    baroI2c.Init.OwnAddress2 = 0;
    baroI2c.Init.OwnAddress2Masks = I2C_OA2_NOMASK;
    baroI2c.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    baroI2c.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
    if (HAL_I2C_Init(&baroI2c) != HAL_OK) {
        Error_Handler();
    }

    baroI2cInitialized = true;
}

/* Only there to catch a dead bus: the baro's longest read, 24 bytes, takes
   0.6 ms, and the rest is room for being preempted, as nexus_xr's
   IMU_SPI_TIMEOUT_MS. */
#define I2C2_TIMEOUT_MS 10U

/* After a timeout the controller can stay busy in the middle of a
   transfer: set up again (which resets it), so the next one starts clean.
   A chip that holds the bus itself still fails, but only for that long. */
static bool i2c2_result(HAL_StatusTypeDef status) {
    if (status == HAL_OK) {
        return true;
    }
    if ((HAL_I2C_GetError(&baroI2c) & HAL_I2C_ERROR_TIMEOUT) != 0U) {
        (void)HAL_I2C_Init(&baroI2c);
    }
    return false;
}

bool board_i2c2_write_reg(uint8_t devAddr, uint8_t reg, uint8_t value) {
    uint8_t const txBuf[2] = {reg, value};
    return i2c2_result(HAL_I2C_Master_Transmit(&baroI2c, (uint16_t)(devAddr << 1), (uint8_t *)txBuf, sizeof(txBuf),
                                               I2C2_TIMEOUT_MS));
}

bool board_i2c2_read_regs(uint8_t devAddr, uint8_t reg, uint8_t *buf, uint8_t len) {
    return i2c2_result(HAL_I2C_Master_Transmit(&baroI2c, (uint16_t)(devAddr << 1), &reg, 1, I2C2_TIMEOUT_MS)) &&
           i2c2_result(HAL_I2C_Master_Receive(&baroI2c, (uint16_t)(devAddr << 1), buf, len, I2C2_TIMEOUT_MS));
}

/* I2C1, AF4, port H: see board.h. Same kernel clock as I2C2, but
   100 kHz: external modules hang on a cable with weak pull-ups, and a
   compass needs only a few bytes per sample. */
#define I2C1_TIMING_100MHZ_100KHZ 0x10C0ECFFU
#define I2C1_TIMEOUT_MS 5U

static I2C_HandleTypeDef extI2c;
static bool extI2cInitialized = false;

bool board_ext_i2c_init(uint8_t portIndex) {
    if (portIndex != HELM_EXT_I2C_PORT) {
        return false;
    }
    if (extI2cInitialized) {
        return true;
    }

    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_I2C1_CLK_ENABLE();

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_6 | GPIO_PIN_7;
    gpioInit.Mode = GPIO_MODE_AF_OD;
    gpioInit.Pull = GPIO_NOPULL; /* the module has its own pull-ups */
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    gpioInit.Alternate = GPIO_AF4_I2C1;
    HAL_GPIO_Init(GPIOB, &gpioInit);

    extI2c.Instance = I2C1;
    extI2c.Init.Timing = I2C1_TIMING_100MHZ_100KHZ;
    extI2c.Init.OwnAddress1 = 0;
    extI2c.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
    extI2c.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
    extI2c.Init.OwnAddress2 = 0;
    extI2c.Init.OwnAddress2Masks = I2C_OA2_NOMASK;
    extI2c.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    extI2c.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
    if (HAL_I2C_Init(&extI2c) != HAL_OK) {
        Error_Handler();
    }

    extI2cInitialized = true;
    return true;
}

bool board_ext_i2c_probe(uint8_t devAddr) {
    return HAL_I2C_IsDeviceReady(&extI2c, (uint16_t)(devAddr << 1), 1, I2C1_TIMEOUT_MS) == HAL_OK;
}

bool board_ext_i2c_write_reg(uint8_t devAddr, uint8_t reg, uint8_t value) {
    return HAL_I2C_Mem_Write(&extI2c, (uint16_t)(devAddr << 1), reg, I2C_MEMADD_SIZE_8BIT, &value, 1,
                             I2C1_TIMEOUT_MS) == HAL_OK;
}

bool board_ext_i2c_read_regs(uint8_t devAddr, uint8_t reg, uint8_t *buf, uint8_t len) {
    return HAL_I2C_Mem_Read(&extI2c, (uint16_t)(devAddr << 1), reg, I2C_MEMADD_SIZE_8BIT, buf, len,
                            I2C1_TIMEOUT_MS) == HAL_OK;
}

/* Battery: see board.h. PC0 is ADC123_INP10, PC1 ADC123_INP11. */

static ADC_HandleTypeDef batteryAdc;

void board_battery_adc_init(void) {
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_ADC12_CLK_ENABLE();

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_0 | GPIO_PIN_1;
    gpioInit.Mode = GPIO_MODE_ANALOG;
    gpioInit.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOC, &gpioInit);

    /* The ADC runs on per_ck, which is HSI after reset. HSI stays on after
       the switch to the PLL, so no other PLL is needed. */
    RCC_PeriphCLKInitTypeDef periphClkInit = {0};
    periphClkInit.PeriphClockSelection = RCC_PERIPHCLK_ADC;
    periphClkInit.AdcClockSelection = RCC_ADCCLKSOURCE_CLKP;
    if (HAL_RCCEx_PeriphCLKConfig(&periphClkInit) != HAL_OK) {
        Error_Handler();
    }

    batteryAdc.Instance = ADC1;
    /* 64 MHz / 16, about 4 MHz (board.h). */
    batteryAdc.Init.ClockPrescaler = ADC_CLOCK_ASYNC_DIV16;
    /* 12-bit, as aoa-boat-controller: battery.c's scale factors assume
       it. */
    batteryAdc.Init.Resolution = ADC_RESOLUTION_12B;
    batteryAdc.Init.ScanConvMode = ADC_SCAN_DISABLE;
    batteryAdc.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
    batteryAdc.Init.LowPowerAutoWait = DISABLE;
    batteryAdc.Init.ContinuousConvMode = DISABLE;
    batteryAdc.Init.NbrOfConversion = 1;
    batteryAdc.Init.DiscontinuousConvMode = DISABLE;
    batteryAdc.Init.ExternalTrigConv = ADC_SOFTWARE_START;
    batteryAdc.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_NONE;
    batteryAdc.Init.ConversionDataManagement = ADC_CONVERSIONDATA_DR;
    batteryAdc.Init.Overrun = ADC_OVR_DATA_OVERWRITTEN;
    batteryAdc.Init.LeftBitShift = ADC_LEFTBITSHIFT_NONE;
    batteryAdc.Init.OversamplingMode = DISABLE;
    if (HAL_ADC_Init(&batteryAdc) != HAL_OK) {
        Error_Handler();
    }

    if (HAL_ADCEx_Calibration_Start(&batteryAdc, ADC_CALIB_OFFSET, ADC_SINGLE_ENDED) != HAL_OK) {
        Error_Handler();
    }
}

/* Blocking, polled reads. The longest but one sample time (387.5
   cycles) lets the divider settle. The first conversion after a channel
   switch is thrown away, as aoa-boat-controller did; whether HAL needs
   that is unknown, and it costs little. */
static uint16_t battery_adc_read_channel(uint32_t channel) {
    ADC_ChannelConfTypeDef chanConfig = {0};
    chanConfig.Channel = channel;
    chanConfig.Rank = ADC_REGULAR_RANK_1;
    chanConfig.SamplingTime = ADC_SAMPLETIME_387CYCLES_5;
    chanConfig.SingleDiff = ADC_SINGLE_ENDED;
    chanConfig.OffsetNumber = ADC_OFFSET_NONE;
    chanConfig.Offset = 0;
    if (HAL_ADC_ConfigChannel(&batteryAdc, &chanConfig) != HAL_OK) {
        Error_Handler();
    }

    HAL_ADC_Start(&batteryAdc);
    HAL_ADC_PollForConversion(&batteryAdc, HAL_MAX_DELAY);
    (void)HAL_ADC_GetValue(&batteryAdc); /* discarded settling read, see above */
    HAL_ADC_Stop(&batteryAdc);

    HAL_ADC_Start(&batteryAdc);
    HAL_ADC_PollForConversion(&batteryAdc, HAL_MAX_DELAY);
    uint16_t const raw = (uint16_t)HAL_ADC_GetValue(&batteryAdc);
    HAL_ADC_Stop(&batteryAdc);

    return raw;
}

uint16_t board_battery_adc_read_voltage_raw(uint8_t index) {
    (void)index; /* one voltage input: VBAT, PC0 */
    return battery_adc_read_channel(ADC_CHANNEL_10);
}

uint16_t board_battery_adc_read_current_raw(void) {
    return battery_adc_read_channel(ADC_CHANNEL_11); /* PC1 */
}

/* CPU temperature: see board.h. ADC3 shares the ADC clock choice with
   ADC1 (per_ck, battery above). The sensor needs a sample time of at
   least 9 us: 387.5 cycles at about 4 MHz is about 97 us. */
static ADC_HandleTypeDef cpuTempAdc;
static bool cpuTempReady;

static bool cpu_temp_init(void) {
    __HAL_RCC_ADC3_CLK_ENABLE();

    RCC_PeriphCLKInitTypeDef periphClkInit = {0};
    periphClkInit.PeriphClockSelection = RCC_PERIPHCLK_ADC;
    periphClkInit.AdcClockSelection = RCC_ADCCLKSOURCE_CLKP;
    if (HAL_RCCEx_PeriphCLKConfig(&periphClkInit) != HAL_OK) {
        return false;
    }

    cpuTempAdc.Instance = ADC3;
    cpuTempAdc.Init.ClockPrescaler = ADC_CLOCK_ASYNC_DIV16;
    cpuTempAdc.Init.Resolution = ADC_RESOLUTION_16B; /* as the calibration values */
    cpuTempAdc.Init.ScanConvMode = ADC_SCAN_DISABLE;
    cpuTempAdc.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
    cpuTempAdc.Init.LowPowerAutoWait = DISABLE;
    cpuTempAdc.Init.ContinuousConvMode = DISABLE;
    cpuTempAdc.Init.NbrOfConversion = 1;
    cpuTempAdc.Init.DiscontinuousConvMode = DISABLE;
    cpuTempAdc.Init.ExternalTrigConv = ADC_SOFTWARE_START;
    cpuTempAdc.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_NONE;
    cpuTempAdc.Init.ConversionDataManagement = ADC_CONVERSIONDATA_DR;
    cpuTempAdc.Init.Overrun = ADC_OVR_DATA_OVERWRITTEN;
    cpuTempAdc.Init.LeftBitShift = ADC_LEFTBITSHIFT_NONE;
    cpuTempAdc.Init.OversamplingMode = DISABLE;
    if (HAL_ADC_Init(&cpuTempAdc) != HAL_OK ||
        HAL_ADCEx_Calibration_Start(&cpuTempAdc, ADC_CALIB_OFFSET, ADC_SINGLE_ENDED) != HAL_OK) {
        return false;
    }

    /* Selecting the channel also turns the sensor on (TSEN). */
    ADC_ChannelConfTypeDef chanConfig = {0};
    chanConfig.Channel = ADC_CHANNEL_TEMPSENSOR;
    chanConfig.Rank = ADC_REGULAR_RANK_1;
    chanConfig.SamplingTime = ADC_SAMPLETIME_387CYCLES_5;
    chanConfig.SingleDiff = ADC_SINGLE_ENDED;
    chanConfig.OffsetNumber = ADC_OFFSET_NONE;
    if (HAL_ADC_ConfigChannel(&cpuTempAdc, &chanConfig) != HAL_OK) {
        return false;
    }
    HAL_Delay(1); /* sensor start-up, at most 25 us */
    return true;
}

bool board_cpu_temp_read_c(float *out) {
    if (!cpuTempReady) {
        cpuTempReady = cpu_temp_init();
        if (!cpuTempReady) {
            return false;
        }
    }
    if (HAL_ADC_Start(&cpuTempAdc) != HAL_OK) {
        return false;
    }
    bool const ok = HAL_ADC_PollForConversion(&cpuTempAdc, 5) == HAL_OK;
    uint32_t const raw = HAL_ADC_GetValue(&cpuTempAdc);
    HAL_ADC_Stop(&cpuTempAdc);
    if (!ok) {
        return false;
    }
    /* Straight line through the two factory points, taken at 3.3 V (this
       board's supply): 30 deg C and 110 (revision Y) or 130 (V). The same
       as __LL_ADC_CALC_TEMPERATURE, which gives whole degrees only. */
    float const cal1 = (float)*TEMPSENSOR_CAL1_ADDR;
    float const cal2 = (float)*TEMPSENSOR_CAL2_ADDR;
    float const span = (float)(TEMPSENSOR_CAL2_TEMP - TEMPSENSOR_CAL1_TEMP);
    *out = ((float)raw - cal1) * span / (cal2 - cal1) + (float)TEMPSENSOR_CAL1_TEMP;
    return true;
}

/* CRSF: see board_crsf_uart_init() in board.h.

   420000 baud is 42 bytes a millisecond; the RX task runs at least every
   10 ms (rx.c), so 420 bytes at most between reads. */
#define CRSF_UART_RING_SIZE 1024

static volatile uint8_t crsfRxBuf[CRSF_UART_RING_SIZE];
static volatile uint16_t crsfRxHead;
static volatile uint16_t crsfRxTail;
static TaskHandle_t crsfRxTask;

typedef struct {
    USART_TypeDef *uart;
    GPIO_TypeDef *rxPort;
    uint16_t rxPin;
    uint8_t alternate;
    IRQn_Type irq;
} CrsfPortPins;

/* Port letter (A=0) to UART and RX pin; see board.h. */
static bool crsf_port_pins(uint8_t portIndex, CrsfPortPins *out) {
    switch (portIndex) {
        case 0: /* A */
            *out = (CrsfPortPins){USART1, GPIOA, GPIO_PIN_10, GPIO_AF7_USART1, USART1_IRQn};
            return true;
        case 3: /* D */
            *out = (CrsfPortPins){UART4, GPIOB, GPIO_PIN_8, GPIO_AF8_UART4, UART4_IRQn};
            return true;
        case 4: /* E */
            *out = (CrsfPortPins){USART6, GPIOC, GPIO_PIN_7, GPIO_AF7_USART6, USART6_IRQn};
            return true;
        case 6: /* G */
            *out = (CrsfPortPins){UART8, GPIOE, GPIO_PIN_0, GPIO_AF8_UART8, UART8_IRQn};
            return true;
        default:
            return false;
    }
}

static void crsf_uart_clock_enable(USART_TypeDef *uart) {
    if (uart == USART1) {
        __HAL_RCC_USART1_CLK_ENABLE();
    } else if (uart == UART4) {
        __HAL_RCC_UART4_CLK_ENABLE();
    } else if (uart == USART6) {
        __HAL_RCC_USART6_CLK_ENABLE();
    } else {
        __HAL_RCC_UART8_CLK_ENABLE();
    }
}

/* HAL only for setup (baud rate from the real clock), then registers, as
   the GPS: the receive and idle interrupts stay on. */
bool board_crsf_uart_init(uint8_t portIndex) {
    CrsfPortPins pins;
    if (!crsf_port_pins(portIndex, &pins)) {
        return false;
    }

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOE_CLK_ENABLE();
    crsf_uart_clock_enable(pins.uart);

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = pins.rxPin;
    gpioInit.Mode = GPIO_MODE_AF_PP;
    gpioInit.Pull = GPIO_PULLUP; /* idles high; a missing receiver reads as idle */
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    gpioInit.Alternate = pins.alternate;
    HAL_GPIO_Init(pins.rxPort, &gpioInit);

    /* Set first: HAL_UART_Init() calls HAL_UART_MspInit(), which must
       leave USART6 alone when CRSF has it (no SBUS DMA). */
    crsfUart = pins.uart;

    /* Static: keeps this function's frame small. Set up once per boot. */
    static UART_HandleTypeDef handle;
    handle = (UART_HandleTypeDef){0};
    handle.Instance = pins.uart;
    handle.Init.BaudRate = 420000;
    handle.Init.WordLength = UART_WORDLENGTH_8B;
    handle.Init.StopBits = UART_STOPBITS_1;
    handle.Init.Parity = UART_PARITY_NONE;
    handle.Init.Mode = UART_MODE_RX;
    handle.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    handle.Init.OverSampling = UART_OVERSAMPLING_16;
    handle.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
    handle.Init.ClockPrescaler = UART_PRESCALER_DIV1;
    if (HAL_UART_Init(&handle) != HAL_OK) {
        Error_Handler();
    }

    LL_USART_EnableIT_RXNE_RXFNE(pins.uart);
    LL_USART_EnableIT_IDLE(pins.uart);
    HAL_NVIC_SetPriority(pins.irq, 5, 0);
    HAL_NVIC_EnableIRQ(pins.irq);
    return true;
}

void board_crsf_uart_set_rx_task(TaskHandle_t task) {
    crsfRxTask = task;
}

bool board_crsf_uart_available(void) {
    return crsfRxHead != crsfRxTail;
}

uint8_t board_crsf_uart_read_byte(void) {
    uint8_t const b = crsfRxBuf[crsfRxTail];
    crsfRxTail = (uint16_t)((crsfRxTail + 1U) % CRSF_UART_RING_SIZE);
    return b;
}

/* Bytes into the ring (a full ring drops the new byte; crsf.c's CRC then
   drops the frame). An idle line ends a burst: wake the RX task. An
   overrun is cleared, or its flag would keep this interrupt firing. */
static void crsf_uart_irq(USART_TypeDef *uart) {
    uint32_t const isr = uart->ISR;
    if ((isr & USART_ISR_RXNE_RXFNE) != 0U) {
        uint8_t const b = (uint8_t)uart->RDR;
        uint16_t const nextHead = (uint16_t)((crsfRxHead + 1U) % CRSF_UART_RING_SIZE);
        if (nextHead != crsfRxTail) {
            crsfRxBuf[crsfRxHead] = b;
            crsfRxHead = nextHead;
        }
    }
    if ((isr & USART_ISR_ORE) != 0U) {
        uart->ICR = USART_ICR_ORECF;
    }
    if ((isr & (USART_ISR_FE | USART_ISR_NE)) != 0U) {
        uart->ICR = USART_ICR_FECF | USART_ICR_NECF;
    }
    if ((isr & USART_ISR_IDLE) != 0U) {
        uart->ICR = USART_ICR_IDLECF;
        if (crsfRxTask != NULL) {
            BaseType_t higherPriorityTaskWoken = pdFALSE;
            vTaskNotifyGiveFromISR(crsfRxTask, &higherPriorityTaskWoken);
            portYIELD_FROM_ISR(higherPriorityTaskWoken);
        }
    }
}

void USART1_IRQHandler(void) {
    crsf_uart_irq(USART1);
}

void UART4_IRQHandler(void) {
    crsf_uart_irq(UART4);
}

void UART8_IRQHandler(void) {
    crsf_uart_irq(UART8);
}

/* GPS: see board_gps_uart_init() in board.h. One ring buffer for both
   ports: only one is ever set up, so the two ISRs never both write. */

/* 115200 baud is 1150 bytes per 100 ms (GPS_TASK_PERIOD_MS). */
#define GPS_UART_RING_SIZE 2048

static volatile uint8_t gpsRxBuf[GPS_UART_RING_SIZE];
static volatile uint16_t gpsRxHead;
static volatile uint16_t gpsRxTail;
static volatile uint32_t gpsRxDropped;

/* The bound port, for board_gps_uart_write(). Its TX pin is only switched
   to the UART while sending: the module is powered on demand, and a TX
   line held high into an unpowered module's RX can feed it through its
   input. Analog the rest of the time, as after reset. */
static USART_TypeDef *gpsUart;
static uint16_t gpsTxPin;
static uint8_t gpsTxAlternate;

/* HAL only for setup (baud rate from the real clock), then registers:
   the receive interrupt stays on, with no gap between bytes as
   HAL_UART_Receive_IT would leave. Priority 5. The ISRs don't call
   FreeRTOS: gps.c polls the ring. */
static bool gps_uart_common_init(UART_HandleTypeDef *huart, IRQn_Type irq) {
    huart->Init.BaudRate = 115200; /* NMEA's near-universal default rate */
    huart->Init.WordLength = UART_WORDLENGTH_8B;
    huart->Init.StopBits = UART_STOPBITS_1;
    huart->Init.Parity = UART_PARITY_NONE;
    huart->Init.Mode = UART_MODE_TX_RX; /* TX idles: its pin isn't connected (above) */
    huart->Init.HwFlowCtl = UART_HWCONTROL_NONE;
    huart->Init.OverSampling = UART_OVERSAMPLING_16;
    huart->Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
    huart->Init.ClockPrescaler = UART_PRESCALER_DIV1;
    if (HAL_UART_Init(huart) != HAL_OK) {
        Error_Handler();
    }

    HAL_NVIC_SetPriority(irq, 5, 0);
    HAL_NVIC_EnableIRQ(irq);
    return true;
}

/* Port B: USART2, RX PD6, TX PD5 only while sending. */
static bool gps_uart_init_port_b(void) {
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_USART2_CLK_ENABLE();

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_6;
    gpioInit.Mode = GPIO_MODE_AF_PP;
    gpioInit.Pull = GPIO_PULLUP;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    gpioInit.Alternate = GPIO_AF7_USART2;
    HAL_GPIO_Init(GPIOD, &gpioInit);

    UART_HandleTypeDef handle = {0};
    handle.Instance = USART2;
    bool const ok = gps_uart_common_init(&handle, USART2_IRQn);
    LL_USART_EnableIT_RXNE(USART2);
    gpsUart = USART2;
    gpsTxPin = GPIO_PIN_5;
    gpsTxAlternate = GPIO_AF7_USART2;
    return ok;
}

/* Port C: USART3, RX PD9, the default gps.port. TX PD8 only while
   sending. */
static bool gps_uart_init_port_c(void) {
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_USART3_CLK_ENABLE();

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_9;
    gpioInit.Mode = GPIO_MODE_AF_PP;
    gpioInit.Pull = GPIO_PULLUP;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    gpioInit.Alternate = GPIO_AF7_USART3;
    HAL_GPIO_Init(GPIOD, &gpioInit);

    UART_HandleTypeDef handle = {0};
    handle.Instance = USART3;
    bool const ok = gps_uart_common_init(&handle, USART3_IRQn);
    LL_USART_EnableIT_RXNE(USART3);
    gpsUart = USART3;
    gpsTxPin = GPIO_PIN_8;
    gpsTxAlternate = GPIO_AF7_USART3;
    return ok;
}

bool board_gps_uart_init(uint8_t portIndex) {
    switch (portIndex) {
        case 1: /* Port B */
            return gps_uart_init_port_b();
        case 2: /* Port C */
            return gps_uart_init_port_c();
        default:
            /* No GPS on this port: set nothing up. gps.c treats it like an
               unplugged module. */
            return false;
    }
}

/* Blocking: about 87 us a byte at 115200. Connects the TX pin, sends,
   waits until the last bit is out, disconnects it again. */
bool board_gps_uart_write(uint8_t const *data, uint16_t len) {
    if (gpsUart == NULL) {
        return false;
    }
    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = gpsTxPin;
    gpioInit.Mode = GPIO_MODE_AF_PP;
    gpioInit.Pull = GPIO_PULLUP;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    gpioInit.Alternate = gpsTxAlternate;
    HAL_GPIO_Init(GPIOD, &gpioInit);

    bool ok = true;
    uint32_t const start = HAL_GetTick();
    uint32_t const limitMs = 10U + len / 8U; /* about twice the time it takes */
    for (uint16_t i = 0; i < len && ok; i++) {
        while ((gpsUart->ISR & USART_ISR_TXE_TXFNF) == 0U && (ok = HAL_GetTick() - start < limitMs)) {
        }
        if (ok) {
            gpsUart->TDR = data[i];
        }
    }
    while (ok && (gpsUart->ISR & USART_ISR_TC) == 0U && (ok = HAL_GetTick() - start < limitMs)) {
    }

    gpioInit.Mode = GPIO_MODE_ANALOG;
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Alternate = 0;
    HAL_GPIO_Init(GPIOD, &gpioInit);
    return ok;
}

uint32_t board_gps_uart_dropped(void) {
    return gpsRxDropped;
}

bool board_gps_uart_available(void) {
    return gpsRxHead != gpsRxTail;
}

uint8_t board_gps_uart_read_byte(void) {
    uint8_t const b = gpsRxBuf[gpsRxTail];
    gpsRxTail = (uint16_t)((gpsRxTail + 1) % GPS_UART_RING_SIZE);
    return b;
}

/* A full ring drops the new byte and counts it. */
static void gps_ring_push(uint8_t b) {
    uint16_t const nextHead = (uint16_t)((gpsRxHead + 1) % GPS_UART_RING_SIZE);
    if (nextHead != gpsRxTail) {
        gpsRxBuf[gpsRxHead] = b;
        gpsRxHead = nextHead;
    } else {
        gpsRxDropped++;
    }
}

void USART2_IRQHandler(void) {
    if (LL_USART_IsActiveFlag_RXNE(USART2)) {
        gps_ring_push((uint8_t)USART2->RDR);
    }
}

void USART3_IRQHandler(void) {
    if (LL_USART_IsActiveFlag_RXNE(USART3)) {
        gps_ring_push((uint8_t)USART3->RDR);
    }
}

/* Reset flags (#101). Read once, then cleared, so the next restart shows
   only its own cause. bootloader_jump_if_requested() reads SFTRSTF before
   this runs. More than one flag is set on most resets (the pin flag
   nearly always), so the most specific one is reported. */
static uint32_t resetFlags;

static void capture_reset_flags(void) {
    resetFlags = RCC->RSR;
    RCC->RSR |= RCC_RSR_RMVF;
}

uint32_t board_reset_flags(void) {
    return resetFlags;
}

const char *board_reset_cause(void) {
    static const struct {
        uint32_t flag;
        const char *name;
    } kCauses[] = {
        {RCC_RSR_IWDG1RSTF, "watchdog"},     {RCC_RSR_WWDG1RSTF, "window watchdog"},
        {RCC_RSR_LPWRRSTF, "low power"},     {RCC_RSR_SFTRSTF, "software"},
        {RCC_RSR_PORRSTF, "power-on"},       {RCC_RSR_BORRSTF, "brownout"},
        {RCC_RSR_PINRSTF, "reset pin"},
    };
    for (size_t i = 0; i < sizeof(kCauses) / sizeof(kCauses[0]); i++) {
        if ((resetFlags & kCauses[i].flag) != 0U) {
            return kCauses[i].name;
        }
    }
    return "unknown";
}

void board_init(void) {
    capture_reset_flags();
    system_clock_config();
    led_init();
}
