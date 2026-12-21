#include "board.h"
#include "board_features.h"
#include "stm32f7xx_hal.h"
#include "stm32f7xx_ll_usart.h"
#include "stm32f7xx_ll_adc.h" /* TEMPSENSOR_CAL* */
#include "FreeRTOS.h"
#include "semphr.h"
#include <stdbool.h>
#include <stddef.h>

/* In src/main.c. */
extern void Error_Handler(void);

/* nexus_xr: see board.h for where each pin comes from. Nothing in this
   file has run on the board yet. */

/* ---- Clock ---- */

/* The crystal's frequency is in neither Rotorflight's nor INAV's config
   (both fall back to 8 MHz). So it is measured before use: TIM11's input
   can be remapped to HSE_RTC (HSE / RTCPRE), and TIM11 counts on the
   internal 16 MHz HSI meanwhile (HSI is within 1 %). Only an 8 MHz
   crystal is used; anything else, or none, leaves the board on HSI.

   Either way the PLL makes the same clocks: 216 MHz core, 54 MHz on both
   APB buses (timers 108 MHz), 48 MHz for USB. HSI is less precise: USB
   may be unreliable on it, UARTs are fine. */
#define HSE_EXPECTED_KHZ 8000U
#define HSE_TOLERANCE_KHZ 160U /* 2 %: HSI's own error, with margin */
#define HSE_RTC_DIVIDER 8U     /* RTCPRE: 8 MHz -> 1 MHz on TIM11 */
#define HSE_CAPTURES 16U       /* each spans 8 HSE_RTC periods (IC prescaler) */

/* Right after power-on the first measurement comes out about 6 % low
   (7543 and 7550 kHz on the bench, 8011-8035 after a reset), so a wrong
   one is tried again before the crystal is given up: 80 ms at most, well
   inside the watchdog's 250. No answer at all isn't tried again: each
   takes over 100 ms to time out. */
#define HSE_MAX_TRIES 25U
#define HSE_RETRY_MS 2U

static uint32_t hseMeasuredKhz;
static uint32_t hseTries;
static bool clockOnHse;

static bool wait_flag(volatile uint32_t const *reg, uint32_t mask) {
    for (uint32_t n = 0; n < 200000U; n++) {
        if ((*reg & mask) != 0U) {
            return true;
        }
    }
    return false;
}

/* HSE frequency in kHz, or 0 if it doesn't start. Runs on reset clocks:
   HSI 16 MHz, no APB dividers, so TIM11 counts at 16 MHz. */
static uint32_t measure_hse_khz(void) {
    RCC->CR |= RCC_CR_HSEON;
    if (!wait_flag(&RCC->CR, RCC_CR_HSERDY)) {
        RCC->CR &= ~RCC_CR_HSEON;
        return 0;
    }
    MODIFY_REG(RCC->CFGR, RCC_CFGR_RTCPRE, HSE_RTC_DIVIDER << RCC_CFGR_RTCPRE_Pos);

    __HAL_RCC_TIM11_CLK_ENABLE();
    TIM11->CR1 = 0;
    TIM11->PSC = 0;
    TIM11->ARR = 0xFFFFU;
    TIM11->OR = TIM_TIM11_HSE;
    /* CC1 input on TI1, capture every 8th edge. */
    TIM11->CCMR1 = TIM_CCMR1_CC1S_0 | TIM_CCMR1_IC1PSC_0 | TIM_CCMR1_IC1PSC_1;
    TIM11->CCER = TIM_CCER_CC1E;
    TIM11->EGR = TIM_EGR_UG;
    TIM11->CR1 = TIM_CR1_CEN;

    uint32_t sum = 0;
    bool ok = wait_flag(&TIM11->SR, TIM_SR_CC1IF);
    uint16_t last = (uint16_t)TIM11->CCR1; /* reading clears CC1IF */
    for (uint32_t i = 0; ok && i < HSE_CAPTURES; i++) {
        ok = wait_flag(&TIM11->SR, TIM_SR_CC1IF);
        uint16_t const now = (uint16_t)TIM11->CCR1;
        sum += (uint16_t)(now - last);
        last = now;
    }

    TIM11->CR1 = 0;
    TIM11->OR = TIM_TIM11_GPIO;
    __HAL_RCC_TIM11_CLK_DISABLE();
    if (!ok || sum == 0U) {
        RCC->CR &= ~RCC_CR_HSEON;
        return 0;
    }
    /* Each capture: 8 HSE_RTC periods = 8 * HSE_RTC_DIVIDER HSE cycles. */
    uint64_t const hseCycles = (uint64_t)HSE_CAPTURES * 8U * HSE_RTC_DIVIDER;
    return (uint32_t)((hseCycles * 16000U) / sum);
}

__attribute__((noinline)) static void system_clock_config(void) {
    do {
        if (hseTries > 0U) {
            HAL_Delay(HSE_RETRY_MS);
        }
        hseTries++;
        hseMeasuredKhz = measure_hse_khz();
        clockOnHse = hseMeasuredKhz + HSE_TOLERANCE_KHZ >= HSE_EXPECTED_KHZ &&
                     hseMeasuredKhz <= HSE_EXPECTED_KHZ + HSE_TOLERANCE_KHZ;
    } while (!clockOnHse && hseMeasuredKhz != 0U && hseTries < HSE_MAX_TRIES);
    if (!clockOnHse) {
        RCC->CR &= ~RCC_CR_HSEON;
    }

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    /* PLL input 1 MHz from either source; x432 = 432 MHz VCO, /2 = 216 MHz
       core, /9 = 48 MHz USB. */
    RCC_OscInitTypeDef oscInit = {0};
    if (clockOnHse) {
        oscInit.OscillatorType = RCC_OSCILLATORTYPE_HSE;
        oscInit.HSEState = RCC_HSE_ON;
        oscInit.PLL.PLLSource = RCC_PLLSOURCE_HSE;
        oscInit.PLL.PLLM = HSE_EXPECTED_KHZ / 1000U;
    } else {
        oscInit.OscillatorType = RCC_OSCILLATORTYPE_HSI;
        oscInit.HSIState = RCC_HSI_ON;
        oscInit.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
        oscInit.PLL.PLLSource = RCC_PLLSOURCE_HSI;
        oscInit.PLL.PLLM = 16;
    }
    oscInit.PLL.PLLState = RCC_PLL_ON;
    oscInit.PLL.PLLN = 432;
    oscInit.PLL.PLLP = RCC_PLLP_DIV2;
    oscInit.PLL.PLLQ = 9;
    if (HAL_RCC_OscConfig(&oscInit) != HAL_OK) {
        Error_Handler();
    }

    /* 216 MHz needs the regulator's over-drive mode. */
    if (HAL_PWREx_EnableOverDrive() != HAL_OK) {
        Error_Handler();
    }

    RCC_ClkInitTypeDef clkInit = {0};
    clkInit.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clkInit.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clkInit.AHBCLKDivider = RCC_SYSCLK_DIV1;
    /* Both /4: 54 MHz, so every timer runs at 108 MHz and the servo code's
       one timer clock holds (board_servo.h). */
    clkInit.APB1CLKDivider = RCC_HCLK_DIV4;
    clkInit.APB2CLKDivider = RCC_HCLK_DIV4;
    if (HAL_RCC_ClockConfig(&clkInit, FLASH_LATENCY_7) != HAL_OK) {
        Error_Handler();
    }

    /* USB's 48 MHz from PLLQ, not the PLLSAI. */
    RCC_PeriphCLKInitTypeDef periphInit = {0};
    periphInit.PeriphClockSelection = RCC_PERIPHCLK_CLK48;
    periphInit.Clk48ClockSelection = RCC_CLK48SOURCE_PLL;
    if (HAL_RCCEx_PeriphCLKConfig(&periphInit) != HAL_OK) {
        Error_Handler();
    }

    /* Flash prefetch and the ART accelerator; the instruction cache. The
       data cache stays off: settings are read straight from flash after a
       write (lib/params/stm32f7.c). */
    __HAL_FLASH_ART_ENABLE();
    __HAL_FLASH_PREFETCH_BUFFER_ENABLE();
    SCB_EnableICache();
}

uint32_t board_hse_measured_khz(void) {
    return hseMeasuredKhz;
}

uint32_t board_hse_measure_tries(void) {
    return hseTries;
}

bool board_clock_on_hse(void) {
    return clockOnHse;
}

/* ---- LED ---- */

/* LED 1 on PC10. Whether it's lit high or low isn't known yet; it blinks
   either way. */
static void led_init(void) {
    __HAL_RCC_GPIOC_CLK_ENABLE();

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_10;
    gpioInit.Mode = GPIO_MODE_OUTPUT_PP;
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOC, &gpioInit);
}

void board_led_toggle(void) {
    HAL_GPIO_TogglePin(GPIOC, GPIO_PIN_10);
}

/* ---- Receiver power ---- */

/* PC8 is Rotorflight's PINIO 1 with pinio_config 129: an output, inverted.
   With its switch off, the normal state, an inverted PINIO drives the pin
   high, and the receiver works then; so high = receiver on. */
static void receiver_power_on(void) {
    __HAL_RCC_GPIOC_CLK_ENABLE();
    HAL_GPIO_WritePin(GPIOC, GPIO_PIN_8, GPIO_PIN_SET);

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_8;
    gpioInit.Mode = GPIO_MODE_OUTPUT_PP;
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOC, &gpioInit);
}

/* ---- CRSF on UART5 ---- */

/* 420000 baud is 42 bytes a millisecond; the RX task reads at least every
   10 ms (rx.c). */
#define CRSF_UART_RING_SIZE 1024U
#define CRSF_PORT_INDEX 4U /* E: the onboard receiver (board_features.h) */

static volatile uint8_t crsfRxBuf[CRSF_UART_RING_SIZE];
static volatile uint16_t crsfRxHead;
static volatile uint16_t crsfRxTail;
static TaskHandle_t crsfRxTask;
static bool crsfBound;

bool board_crsf_uart_init(uint8_t portIndex) {
    if (portIndex != CRSF_PORT_INDEX) {
        return false;
    }

    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_UART5_CLK_ENABLE();

    /* RX PD2 and TX PC12 (telemetry, #19), both AF8. */
    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_2;
    gpioInit.Mode = GPIO_MODE_AF_PP;
    gpioInit.Pull = GPIO_PULLUP;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    gpioInit.Alternate = GPIO_AF8_UART5;
    HAL_GPIO_Init(GPIOD, &gpioInit);
    gpioInit.Pin = GPIO_PIN_12;
    HAL_GPIO_Init(GPIOC, &gpioInit);

    /* Static: keeps this function's frame small. Set up once per boot. */
    static UART_HandleTypeDef handle;
    handle = (UART_HandleTypeDef){0};
    handle.Instance = UART5;
    handle.Init.BaudRate = 420000;
    handle.Init.WordLength = UART_WORDLENGTH_8B;
    handle.Init.StopBits = UART_STOPBITS_1;
    handle.Init.Parity = UART_PARITY_NONE;
    handle.Init.Mode = UART_MODE_TX_RX;
    handle.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    handle.Init.OverSampling = UART_OVERSAMPLING_16;
    handle.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
    if (HAL_UART_Init(&handle) != HAL_OK) {
        Error_Handler();
    }

    LL_USART_EnableIT_RXNE(UART5);
    LL_USART_EnableIT_IDLE(UART5);
    HAL_NVIC_SetPriority(UART5_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(UART5_IRQn);
    crsfBound = true;
    return true;
}

/* Byte by byte into TDR: a telemetry frame is at most 64 bytes, about
   1.5 ms. The interrupt only reads, so the two don't interfere. A byte
   that doesn't go out within about 1 ms means the UART is stuck. */
bool board_crsf_uart_write(uint8_t const *data, uint8_t len) {
    if (!crsfBound) {
        return false;
    }
    for (uint8_t i = 0; i < len; i++) {
        uint32_t spins = 0;
        while ((UART5->ISR & USART_ISR_TXE) == 0U) {
            if (++spins > 100000U) {
                return false;
            }
        }
        UART5->TDR = data[i];
    }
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

/* As matek_h743's: bytes into the ring, error flags cleared so the
   interrupt can't keep firing, and a wake when the line goes idle. */
void UART5_IRQHandler(void) {
    uint32_t const isr = UART5->ISR;
    if ((isr & USART_ISR_RXNE) != 0U) {
        uint8_t const b = (uint8_t)UART5->RDR;
        uint16_t const nextHead = (uint16_t)((crsfRxHead + 1U) % CRSF_UART_RING_SIZE);
        if (nextHead != crsfRxTail) {
            crsfRxBuf[crsfRxHead] = b;
            crsfRxHead = nextHead;
        }
    }
    if ((isr & USART_ISR_ORE) != 0U) {
        UART5->ICR = USART_ICR_ORECF;
    }
    if ((isr & (USART_ISR_FE | USART_ISR_NE)) != 0U) {
        UART5->ICR = USART_ICR_FECF | USART_ICR_NCF;
    }
    if ((isr & USART_ISR_IDLE) != 0U) {
        UART5->ICR = USART_ICR_IDLECF;
        if (crsfRxTask != NULL) {
            BaseType_t higherPriorityTaskWoken = pdFALSE;
            vTaskNotifyGiveFromISR(crsfRxTask, &higherPriorityTaskWoken);
            portYIELD_FROM_ISR(higherPriorityTaskWoken);
        }
    }
}

/* ---- GPS on port A, B or C ---- */

/* 115200 baud is 1150 bytes per 100 ms (GPS_TASK_PERIOD_MS). */
#define GPS_UART_RING_SIZE 2048U

typedef struct {
    USART_TypeDef *uart;
    GPIO_TypeDef *gpio;
    uint16_t rxPin; /* the chip's TX pin: TX and RX are swapped (board.h) */
    uint16_t txPin;
    uint8_t alternate;
    IRQn_Type irq;
} GpsPort;

/* Indexed by port (A=0). */
static GpsPort const kGpsPorts[] = {
    {UART4, GPIOA, GPIO_PIN_0, GPIO_PIN_1, GPIO_AF8_UART4, UART4_IRQn},
    {USART6, GPIOC, GPIO_PIN_6, GPIO_PIN_7, GPIO_AF8_USART6, USART6_IRQn},
    {USART3, GPIOB, GPIO_PIN_10, GPIO_PIN_11, GPIO_AF7_USART3, USART3_IRQn},
};

static volatile uint8_t gpsRxBuf[GPS_UART_RING_SIZE];
static volatile uint16_t gpsRxHead;
static volatile uint16_t gpsRxTail;
static volatile uint32_t gpsRxDropped;
static GpsPort const *gpsPort;

bool board_gps_uart_init(uint8_t portIndex) {
    if (portIndex >= sizeof(kGpsPorts) / sizeof(kGpsPorts[0])) {
        return false;
    }
    GpsPort const *const p = &kGpsPorts[portIndex];

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    if (p->uart == UART4) {
        __HAL_RCC_UART4_CLK_ENABLE();
    } else if (p->uart == USART6) {
        __HAL_RCC_USART6_CLK_ENABLE();
    } else {
        __HAL_RCC_USART3_CLK_ENABLE();
    }

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = p->rxPin;
    gpioInit.Mode = GPIO_MODE_AF_PP;
    gpioInit.Pull = GPIO_PULLUP;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    gpioInit.Alternate = p->alternate;
    HAL_GPIO_Init(p->gpio, &gpioInit);

    /* Static: keeps this function's frame small. Set up once per boot. */
    static UART_HandleTypeDef handle;
    handle = (UART_HandleTypeDef){0};
    handle.Instance = p->uart;
    handle.Init.BaudRate = 115200; /* NMEA's near-universal default rate */
    handle.Init.WordLength = UART_WORDLENGTH_8B;
    handle.Init.StopBits = UART_STOPBITS_1;
    handle.Init.Parity = UART_PARITY_NONE;
    handle.Init.Mode = UART_MODE_TX_RX; /* TX idles: its pin isn't connected */
    handle.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    handle.Init.OverSampling = UART_OVERSAMPLING_16;
    handle.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
    handle.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_SWAP_INIT;
    handle.AdvancedInit.Swap = UART_ADVFEATURE_SWAP_ENABLE;
    if (HAL_UART_Init(&handle) != HAL_OK) {
        Error_Handler();
    }

    /* Priority 5; the ISR doesn't call FreeRTOS, gps.c polls the ring. */
    LL_USART_EnableIT_RXNE(p->uart);
    HAL_NVIC_SetPriority(p->irq, 5, 0);
    HAL_NVIC_EnableIRQ(p->irq);
    gpsPort = p;
    return true;
}

/* Blocking: about 87 us a byte at 115200. Connects the TX pin, sends,
   waits until the last bit is out, disconnects it again (board.h). */
bool board_gps_uart_write(uint8_t const *data, uint16_t len) {
    GpsPort const *const p = gpsPort;
    if (p == NULL) {
        return false;
    }
    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = p->txPin;
    gpioInit.Mode = GPIO_MODE_AF_PP;
    gpioInit.Pull = GPIO_PULLUP;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    gpioInit.Alternate = p->alternate;
    HAL_GPIO_Init(p->gpio, &gpioInit);

    bool ok = true;
    uint32_t const start = HAL_GetTick();
    uint32_t const limitMs = 10U + len / 8U; /* about twice the time it takes */
    for (uint16_t i = 0; i < len && ok; i++) {
        while ((p->uart->ISR & USART_ISR_TXE) == 0U && (ok = HAL_GetTick() - start < limitMs)) {
        }
        if (ok) {
            p->uart->TDR = data[i];
        }
    }
    while (ok && (p->uart->ISR & USART_ISR_TC) == 0U && (ok = HAL_GetTick() - start < limitMs)) {
    }

    gpioInit.Mode = GPIO_MODE_ANALOG;
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Alternate = 0;
    HAL_GPIO_Init(p->gpio, &gpioInit);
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
    gpsRxTail = (uint16_t)((gpsRxTail + 1U) % GPS_UART_RING_SIZE);
    return b;
}

/* A full ring drops the new byte and counts it. Error flags are cleared
   so the interrupt can't keep firing. */
static void gps_uart_irq(USART_TypeDef *uart) {
    uint32_t const isr = uart->ISR;
    if ((isr & USART_ISR_RXNE) != 0U) {
        uint8_t const b = (uint8_t)uart->RDR;
        uint16_t const nextHead = (uint16_t)((gpsRxHead + 1U) % GPS_UART_RING_SIZE);
        if (nextHead != gpsRxTail) {
            gpsRxBuf[gpsRxHead] = b;
            gpsRxHead = nextHead;
        } else {
            gpsRxDropped++;
        }
    }
    if ((isr & (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NE)) != 0U) {
        uart->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NCF;
    }
}

void UART4_IRQHandler(void) {
    gps_uart_irq(UART4);
}

void USART6_IRQHandler(void) {
    gps_uart_irq(USART6);
}

void USART3_IRQHandler(void) {
    gps_uart_irq(USART3);
}

/* ---- External I2C on port C or D ---- */

/* 100 kHz from PCLK1 (54 MHz, the reset default kernel clock): PRESC 8
   (6 MHz), SCLDEL 7, SDADEL 2, SCLH 24, SCLL 29: 5.0 us low, 4.2 us high.
   External modules hang on a cable with weak pull-ups, and a compass
   needs only a few bytes per sample (as matek_h743). */
#define EXT_I2C_TIMING_54MHZ_100KHZ 0x8072181DU
#define EXT_I2C_TIMEOUT_MS 5U
#define EXT_I2C_PORT_C 2U
#define EXT_I2C_PORT_D 3U

static I2C_HandleTypeDef extI2c;

bool board_ext_i2c_init(uint8_t portIndex) {
    if (portIndex != EXT_I2C_PORT_C && portIndex != EXT_I2C_PORT_D) {
        return false;
    }
    if (extI2c.Instance != NULL) {
        return true;
    }

    __HAL_RCC_GPIOB_CLK_ENABLE();
    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Mode = GPIO_MODE_AF_OD;
    /* The chip's own, about 40 kOhm: without them the M9N's IST8310 doesn't
       answer on port C (bench, 2026-12-16), so neither the board nor the
       module pulls these lines up. Weak, but enough at 100 kHz on a short
       cable. */
    gpioInit.Pull = GPIO_PULLUP;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    if (portIndex == EXT_I2C_PORT_C) {
        __HAL_RCC_I2C2_CLK_ENABLE();
        gpioInit.Pin = GPIO_PIN_10 | GPIO_PIN_11;
        gpioInit.Alternate = GPIO_AF4_I2C2;
        extI2c.Instance = I2C2;
    } else {
        __HAL_RCC_I2C1_CLK_ENABLE();
        gpioInit.Pin = GPIO_PIN_6 | GPIO_PIN_7;
        gpioInit.Alternate = GPIO_AF4_I2C1;
        extI2c.Instance = I2C1;
    }
    HAL_GPIO_Init(GPIOB, &gpioInit);

    extI2c.Init.Timing = EXT_I2C_TIMING_54MHZ_100KHZ;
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
    return true;
}

bool board_ext_i2c_probe(uint8_t devAddr) {
    return HAL_I2C_IsDeviceReady(&extI2c, (uint16_t)(devAddr << 1), 1, EXT_I2C_TIMEOUT_MS) == HAL_OK;
}

bool board_ext_i2c_write_reg(uint8_t devAddr, uint8_t reg, uint8_t value) {
    return HAL_I2C_Mem_Write(&extI2c, (uint16_t)(devAddr << 1), reg, I2C_MEMADD_SIZE_8BIT, &value, 1,
                             EXT_I2C_TIMEOUT_MS) == HAL_OK;
}

bool board_ext_i2c_read_regs(uint8_t devAddr, uint8_t reg, uint8_t *buf, uint8_t len) {
    return HAL_I2C_Mem_Read(&extI2c, (uint16_t)(devAddr << 1), reg, I2C_MEMADD_SIZE_8BIT, buf, len,
                            EXT_I2C_TIMEOUT_MS) == HAL_OK;
}

/* ---- ADC1: voltages and the CPU's temperature ---- */

/* The battery task reads the voltages and the CLI the temperature, both
   on ADC1, so they take turns: the mutex is created in board_init(),
   before any task runs, and whichever caller comes first sets the ADC
   up. */
static ADC_HandleTypeDef adc1;
static bool adc1Ready;
static bool adc1Tried;
static SemaphoreHandle_t adc1Lock;

#define ADC1_LOCK_WAIT_MS 10U

/* In battery.input's order (board_features.h): BEC PC1, EXT-V PC0, BUS
   PC2. ADC123_IN11, IN10, IN12. */
static uint32_t const kBatteryChannels[HELM_BATTERY_VOLTAGE_COUNT] = {ADC_CHANNEL_11, ADC_CHANNEL_10,
                                                                      ADC_CHANNEL_12};

/* With the lock held. */
static void adc1_init_once(void) {
    if (adc1Tried) {
        return;
    }
    adc1Tried = true;

    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_ADC1_CLK_ENABLE();

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2;
    gpioInit.Mode = GPIO_MODE_ANALOG;
    gpioInit.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOC, &gpioInit);

    adc1.Instance = ADC1;
    /* APB2 54 MHz / 4 = 13.5 MHz; the F7's ADC takes up to 36 MHz. */
    adc1.Init.ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV4;
    adc1.Init.Resolution = ADC_RESOLUTION_12B; /* battery.c assumes 12-bit, as do the calibration values */
    adc1.Init.ScanConvMode = DISABLE;
    adc1.Init.ContinuousConvMode = DISABLE;
    adc1.Init.DiscontinuousConvMode = DISABLE;
    adc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_NONE;
    adc1.Init.ExternalTrigConv = ADC_SOFTWARE_START;
    adc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;
    adc1.Init.NbrOfConversion = 1;
    adc1.Init.DMAContinuousRequests = DISABLE;
    adc1.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
    adc1Ready = HAL_ADC_Init(&adc1) == HAL_OK;
}

/* Blocking, polled, with the lock held. 480 cycles at 13.5 MHz (36 us)
   lets the divider's high impedance charge the sampling capacitor, and is
   more than the temperature sensor's 10 us. As on matek_h743, the first
   conversion after a channel switch is thrown away; for the temperature
   sensor that also covers its start-up the first time. False if the ADC
   didn't start or a conversion doesn't finish within 2 ms. */
static bool adc1_read_locked(uint32_t channel, uint16_t *raw) {
    ADC_ChannelConfTypeDef chanConfig = {0};
    chanConfig.Channel = channel;
    chanConfig.Rank = 1;
    chanConfig.SamplingTime = ADC_SAMPLETIME_480CYCLES;
    if (!adc1Ready || HAL_ADC_ConfigChannel(&adc1, &chanConfig) != HAL_OK) {
        return false;
    }
    for (int pass = 0; pass < 2; pass++) {
        HAL_ADC_Start(&adc1);
        if (HAL_ADC_PollForConversion(&adc1, 2) != HAL_OK) {
            HAL_ADC_Stop(&adc1);
            return false;
        }
        *raw = (uint16_t)HAL_ADC_GetValue(&adc1);
        HAL_ADC_Stop(&adc1);
    }
    return true;
}

static bool adc1_read(uint32_t channel, uint16_t *raw) {
    if (adc1Lock == NULL || xSemaphoreTake(adc1Lock, pdMS_TO_TICKS(ADC1_LOCK_WAIT_MS)) != pdTRUE) {
        return false;
    }
    adc1_init_once();
    bool const ok = adc1_read_locked(channel, raw);
    xSemaphoreGive(adc1Lock);
    return ok;
}

void board_battery_adc_init(void) {
    uint16_t unused;
    (void)adc1_read(kBatteryChannels[0], &unused); /* sets the ADC up */
}

/* 0 if the read failed, as battery.c expects. */
uint16_t board_battery_adc_read_voltage_raw(uint8_t index) {
    uint16_t raw = 0;
    if (index >= HELM_BATTERY_VOLTAGE_COUNT || !adc1_read(kBatteryChannels[index], &raw)) {
        return 0;
    }
    return raw;
}

bool board_cpu_temp_read_c(float *out) {
    uint16_t raw;
    if (!adc1_read(ADC_CHANNEL_TEMPSENSOR, &raw)) {
        return false;
    }
    /* Straight line through the two factory points, taken at 3.3 V (this
       board's supply): 30 and 110 deg C, as on matek_h743. */
    float const cal1 = (float)*TEMPSENSOR_CAL1_ADDR;
    float const cal2 = (float)*TEMPSENSOR_CAL2_ADDR;
    float const span = (float)(TEMPSENSOR_CAL2_TEMP - TEMPSENSOR_CAL1_TEMP);
    *out = ((float)raw - cal1) * span / (cal2 - cal1) + (float)TEMPSENSOR_CAL1_TEMP;
    return true;
}

/* ---- IMU on SPI1 ---- */

static SPI_HandleTypeDef imuSpi;

static void imu_spi_cs_low(void) {
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_4, GPIO_PIN_RESET);
}

static void imu_spi_cs_high(void) {
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_4, GPIO_PIN_SET);
}

void board_imu_spi_init(void) {
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_SPI1_CLK_ENABLE();

    /* SCK PA5, MISO PA6, MOSI PA7: AF5. */
    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_5 | GPIO_PIN_6 | GPIO_PIN_7;
    gpioInit.Mode = GPIO_MODE_AF_PP;
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Speed = GPIO_SPEED_FREQ_HIGH;
    gpioInit.Alternate = GPIO_AF5_SPI1;
    HAL_GPIO_Init(GPIOA, &gpioInit);

    /* Chip select PA4 as a GPIO, idle high. */
    imu_spi_cs_high();
    gpioInit.Pin = GPIO_PIN_4;
    gpioInit.Mode = GPIO_MODE_OUTPUT_PP;
    gpioInit.Alternate = 0;
    HAL_GPIO_Init(GPIOA, &gpioInit);

    /* APB2 54 MHz / 4 = 13.5 MHz; the ICM42688P takes up to 24 MHz. The
       FIFO read moves about 1.4 KB every 20 ms at 4 kHz (#43): 0.85 ms at
       this rate. At 6.75 MHz the IMU task spent 11 % of the CPU waiting
       on it; the first try's 844 kHz overran IMU_SPI_TIMEOUT_MS (#49). */
    imuSpi.Instance = SPI1;
    imuSpi.Init.Mode = SPI_MODE_MASTER;
    imuSpi.Init.Direction = SPI_DIRECTION_2LINES;
    imuSpi.Init.DataSize = SPI_DATASIZE_8BIT;
    imuSpi.Init.CLKPolarity = SPI_POLARITY_LOW; /* mode 0 */
    imuSpi.Init.CLKPhase = SPI_PHASE_1EDGE;
    imuSpi.Init.NSS = SPI_NSS_SOFT;
    imuSpi.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_4;
    imuSpi.Init.FirstBit = SPI_FIRSTBIT_MSB;
    imuSpi.Init.TIMode = SPI_TIMODE_DISABLE;
    imuSpi.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
    imuSpi.Init.NSSPMode = SPI_NSS_PULSE_DISABLE;
    if (HAL_SPI_Init(&imuSpi) != HAL_OK) {
        Error_Handler();
    }
}

/* Only there to catch a dead bus. A 240-byte read takes 0.15 ms, but a
   task of the same priority can take the CPU for a 1 ms time slice in
   the middle of it, and HAL counts whole ticks: at 2 ms a read that only
   waited for the compass task's turn (#171) failed, about one in five
   while the two ran in step (#175). */
#define IMU_SPI_TIMEOUT_MS 10U

bool board_imu_spi_write_reg(uint8_t reg, uint8_t value) {
    uint8_t const txBuf[2] = {(uint8_t)(reg & 0x7FU), value}; /* MSB clear = write */

    imu_spi_cs_low();
    bool const ok = HAL_SPI_Transmit(&imuSpi, (uint8_t *)txBuf, sizeof(txBuf), IMU_SPI_TIMEOUT_MS) == HAL_OK;
    imu_spi_cs_high();
    return ok;
}

bool board_imu_spi_read_regs(uint8_t startReg, uint8_t *buf, uint8_t len) {
    uint8_t const addr = (uint8_t)(startReg | 0x80U); /* MSB set = read */

    imu_spi_cs_low();
    bool const ok = HAL_SPI_Transmit(&imuSpi, (uint8_t *)&addr, 1, IMU_SPI_TIMEOUT_MS) == HAL_OK &&
                    HAL_SPI_Receive(&imuSpi, buf, len, IMU_SPI_TIMEOUT_MS) == HAL_OK;
    imu_spi_cs_high();
    return ok;
}

/* ---- Blackbox flash on SPI2 (#127) ---- */

static SPI_HandleTypeDef flashSpi;
static bool flashSpiReady;

void board_flash_spi_init(void) {
    if (flashSpiReady) {
        return;
    }
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_SPI2_CLK_ENABLE();

    /* Chip select PB12 as a GPIO, high before it's an output. */
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_12, GPIO_PIN_SET);
    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_12;
    gpioInit.Mode = GPIO_MODE_OUTPUT_PP;
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOB, &gpioInit);

    /* SCK PB13, MISO PB14, MOSI PB15: AF5. */
    gpioInit.Pin = GPIO_PIN_13 | GPIO_PIN_14 | GPIO_PIN_15;
    gpioInit.Mode = GPIO_MODE_AF_PP;
    gpioInit.Alternate = GPIO_AF5_SPI2;
    HAL_GPIO_Init(GPIOB, &gpioInit);

    /* APB1 54 MHz / 4 = 13.5 MHz; the W25N takes up to 104 MHz. A page
       (2 KiB) moves in about 1.2 ms. */
    flashSpi.Instance = SPI2;
    flashSpi.Init.Mode = SPI_MODE_MASTER;
    flashSpi.Init.Direction = SPI_DIRECTION_2LINES;
    flashSpi.Init.DataSize = SPI_DATASIZE_8BIT;
    flashSpi.Init.CLKPolarity = SPI_POLARITY_LOW; /* mode 0 */
    flashSpi.Init.CLKPhase = SPI_PHASE_1EDGE;
    flashSpi.Init.NSS = SPI_NSS_SOFT;
    flashSpi.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_4;
    flashSpi.Init.FirstBit = SPI_FIRSTBIT_MSB;
    flashSpi.Init.TIMode = SPI_TIMODE_DISABLE;
    flashSpi.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
    flashSpi.Init.NSSPMode = SPI_NSS_PULSE_DISABLE;
    if (HAL_SPI_Init(&flashSpi) != HAL_OK) {
        Error_Handler();
    }
    flashSpiReady = true;
}

/* A page at 13.5 MHz is 1.2 ms; the rest is room for being preempted:
   the F7 only clocks while the HAL feeds it, so a pause loses nothing. */
#define FLASH_SPI_TIMEOUT_MS 10U

bool board_flash_spi(uint8_t const *cmd, uint8_t cmdLen, uint8_t const *tx, uint8_t *rx, uint16_t len) {
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_12, GPIO_PIN_RESET);
    bool ok = HAL_SPI_Transmit(&flashSpi, (uint8_t *)cmd, cmdLen, FLASH_SPI_TIMEOUT_MS) == HAL_OK;
    if (ok && len > 0U) {
        ok = tx != NULL ? HAL_SPI_Transmit(&flashSpi, (uint8_t *)tx, len, FLASH_SPI_TIMEOUT_MS) == HAL_OK
                        : HAL_SPI_Receive(&flashSpi, rx, len, FLASH_SPI_TIMEOUT_MS) == HAL_OK;
    }
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_12, GPIO_PIN_SET);
    return ok;
}

/* ---- Watchdog ---- */

/* IWDG on LSI (32 kHz nominal) / 32 = 1 ms per count; reload 249 gives
   about 250 ms, as on matek_h743. */
static IWDG_HandleTypeDef iwdg;

void board_iwdg_init(void) {
    iwdg.Instance = IWDG;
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

/* ---- Reset cause (#101) ---- */

static uint32_t resetFlags;

static void capture_reset_flags(void) {
    resetFlags = RCC->CSR;
    RCC->CSR |= RCC_CSR_RMVF;
}

uint32_t board_reset_flags(void) {
    return resetFlags;
}

const char *board_reset_cause(void) {
    static const struct {
        uint32_t flag;
        const char *name;
    } kCauses[] = {
        {RCC_CSR_IWDGRSTF, "watchdog"}, {RCC_CSR_WWDGRSTF, "window watchdog"},
        {RCC_CSR_LPWRRSTF, "low power"}, {RCC_CSR_SFTRSTF, "software"},
        {RCC_CSR_PORRSTF, "power-on"},   {RCC_CSR_BORRSTF, "brownout"},
        {RCC_CSR_PINRSTF, "reset pin"},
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
    receiver_power_on();
    adc1Lock = xSemaphoreCreateMutex(); /* before any task can use ADC1 */
}
