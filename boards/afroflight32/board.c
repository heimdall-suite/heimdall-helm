#include "board.h"
#include "stm32f1xx_hal.h"

#include <stddef.h>

/* In src/main.c. */
extern void Error_Handler(void);

/* Clock tree: 12 MHz HSE x 6 = 72 MHz, APB1 HCLK/2 (36 MHz, the F103's
   limit), APB2 HCLK/1.

   From aoa-boat-controller's clock_config.cpp. The owner confirmed the
   12 MHz crystal on this board, as Cleanflight configures it. Without
   this the chip runs on the 8 MHz HSI, which is too imprecise for UART
   baud rates. */
static void system_clock_config(void) {
    /* PB4 and PA15 belong to JTAG after reset. Turn JTAG off (SWD stays)
       to use them as GPIO. */
    __HAL_RCC_AFIO_CLK_ENABLE();
    __HAL_AFIO_REMAP_SWJ_NOJTAG();

    RCC_OscInitTypeDef oscInit = {0};
    oscInit.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    oscInit.HSEState = RCC_HSE_ON;
    oscInit.PLL.PLLState = RCC_PLL_ON;
    oscInit.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    oscInit.PLL.PLLMUL = RCC_PLL_MUL6; /* 12MHz x 6 = 72MHz */
    if (HAL_RCC_OscConfig(&oscInit) != HAL_OK) {
        Error_Handler();
    }

    RCC_ClkInitTypeDef clkInit = {0};
    clkInit.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 |
                         RCC_CLOCKTYPE_PCLK2;
    clkInit.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clkInit.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clkInit.APB1CLKDivider = RCC_HCLK_DIV2;
    clkInit.APB2CLKDivider = RCC_HCLK_DIV1;
    if (HAL_RCC_ClockConfig(&clkInit, FLASH_LATENCY_2) != HAL_OK) {
        Error_Handler();
    }
}

static void led_init(void) {
    __HAL_RCC_GPIOB_CLK_ENABLE();

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_4;
    gpioInit.Mode = GPIO_MODE_OUTPUT_PP;
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOB, &gpioInit);

    /* active-low: start off */
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_4, GPIO_PIN_SET);
}

void board_led_toggle(void) {
    HAL_GPIO_TogglePin(GPIOB, GPIO_PIN_4);
}

/* IWDG (#11). Same registers and HAL calls as the H7 (RM0008); the F1
   has no window mode. HAL_IWDG_Init starts LSI itself.

   LSI is 40 kHz nominal here, not 32: / 32 = 0.8 ms per count, reload 311
   gives 249.6 ms, about the H7's 250 ms (25 supervisor sweeps). LSI
   varies a lot with temperature.

   Checked on this board: `diag wedge` stopped the supervisor, and uptime
   in `status` went from 31241 ms to 581 ms, a reset. */
static IWDG_HandleTypeDef iwdg;

void board_iwdg_init(void) {
    iwdg.Instance = IWDG;
    iwdg.Init.Prescaler = IWDG_PRESCALER_32;
    iwdg.Init.Reload = 311;
    if (HAL_IWDG_Init(&iwdg) != HAL_OK) {
        Error_Handler();
    }
}

void board_iwdg_refresh(void) {
    HAL_IWDG_Refresh(&iwdg);
}

/* I2C2: see board.h. 400 kHz, which both chips support. PB10/PB11 is
   I2C2's only pin choice on this chip, so no remap. */

static I2C_HandleTypeDef imuI2c;
static bool imuI2cInitialized = false;

void board_i2c2_init(void) {
    if (imuI2cInitialized) {
        return;
    }

    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_I2C2_CLK_ENABLE();

    /* Open drain; the board's pull-ups pull high. */
    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = GPIO_PIN_10 | GPIO_PIN_11;
    gpioInit.Mode = GPIO_MODE_AF_OD;
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOB, &gpioInit);

    imuI2c.Instance = I2C2;
    imuI2c.Init.ClockSpeed = 400000;
    imuI2c.Init.DutyCycle = I2C_DUTYCYCLE_2;
    imuI2c.Init.OwnAddress1 = 0;
    imuI2c.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
    imuI2c.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
    imuI2c.Init.OwnAddress2 = 0;
    imuI2c.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    imuI2c.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
    if (HAL_I2C_Init(&imuI2c) != HAL_OK) {
        Error_Handler();
    }

    imuI2cInitialized = true;
}

/* Only there to catch a dead bus. The longest read a call can ask for, 255
   bytes, takes 6 ms, and the CPU moves every byte, so sharing it with
   another task stretches that. */
#define I2C2_TIMEOUT_MS 20U

/* After a timeout the controller can stay busy in the middle of a
   transfer: set up again (which resets it), so the next one starts clean.
   A chip that holds the bus itself still fails, but only for that long. */
static bool i2c2_result(HAL_StatusTypeDef status) {
    if (status == HAL_OK) {
        return true;
    }
    if ((HAL_I2C_GetError(&imuI2c) & HAL_I2C_ERROR_TIMEOUT) != 0U) {
        (void)HAL_I2C_Init(&imuI2c);
    }
    return false;
}

bool board_i2c2_write_reg(uint8_t devAddr, uint8_t reg, uint8_t value) {
    uint8_t const txBuf[2] = {reg, value};
    return i2c2_result(HAL_I2C_Master_Transmit(&imuI2c, (uint16_t)(devAddr << 1), (uint8_t *)txBuf, sizeof(txBuf),
                                               I2C2_TIMEOUT_MS));
}

bool board_i2c2_read_regs(uint8_t devAddr, uint8_t reg, uint8_t *buf, uint8_t len) {
    return i2c2_result(HAL_I2C_Master_Transmit(&imuI2c, (uint16_t)(devAddr << 1), &reg, 1, I2C2_TIMEOUT_MS)) &&
           i2c2_result(HAL_I2C_Master_Receive(&imuI2c, (uint16_t)(devAddr << 1), buf, len, I2C2_TIMEOUT_MS));
}

/* Reset flags (#101). Read once, then cleared, so the next restart shows
   only its own cause. bootloader_jump_if_requested() reads SFTRSTF before
   this runs. More than one flag is set on most resets (the pin flag
   nearly always), so the most specific one is reported. */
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
        {RCC_CSR_IWDGRSTF, "watchdog"},     {RCC_CSR_WWDGRSTF, "window watchdog"},
        {RCC_CSR_LPWRRSTF, "low power"},     {RCC_CSR_SFTRSTF, "software"},
        {RCC_CSR_PORRSTF, "power-on"},
        {RCC_CSR_PINRSTF, "reset pin"},
    };
    for (size_t i = 0; i < sizeof(kCauses) / sizeof(kCauses[0]); i++) {
        if ((resetFlags & kCauses[i].flag) != 0U) {
            return kCauses[i].name;
        }
    }
    return "unknown";
}

/* CPU temperature (#22): ADC1 channel 16, read on demand. The F103 has no
   factory calibration, so this uses the datasheet's typical line (DS5319,
   "Temperature sensor characteristics"): 1.43 V at 25 deg C, 4.3 mV per
   degree, falling as it warms. V25 alone spans 1.34-1.52 V between chips,
   about +-20 deg C, so the value shows change, not the true temperature.
   VDDA is taken as 3.3 V. Registers, not the HAL ADC driver: one channel,
   one conversion. Only the CLI task reads it. */
#define CPU_TEMP_V25 1.43f
#define CPU_TEMP_SLOPE_V_PER_C 0.0043f
#define CPU_TEMP_VDDA 3.3f

static bool cpuTempReady = false;

static void cpu_temp_init(void) {
    /* ADC clock: APB2 72 MHz / 6 = 12 MHz, under the 14 MHz limit. */
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_ADCPRE) | RCC_CFGR_ADCPRE_DIV6;
    RCC->APB2ENR |= RCC_APB2ENR_ADC1EN;
    (void)RCC->APB2ENR;

    /* Power on with the sensor enabled; the sensor needs ~10 us to start. */
    ADC1->CR1 = 0U;
    ADC1->CR2 = ADC_CR2_TSVREFE | ADC_CR2_ADON;
    HAL_Delay(1);

    /* Self-calibration, after at least two ADC clocks powered on. */
    ADC1->CR2 |= ADC_CR2_RSTCAL;
    while ((ADC1->CR2 & ADC_CR2_RSTCAL) != 0U) {
    }
    ADC1->CR2 |= ADC_CR2_CAL;
    while ((ADC1->CR2 & ADC_CR2_CAL) != 0U) {
    }

    /* Channel 16 alone, 239.5 cycles (20 us; the sensor wants 17.1 us). */
    ADC1->SMPR1 = (ADC1->SMPR1 & ~ADC_SMPR1_SMP16) | ADC_SMPR1_SMP16;
    ADC1->SQR1 = 0U;
    ADC1->SQR3 = 16U;
    cpuTempReady = true;
}

bool board_cpu_temp_read_c(float *out) {
    if (!cpuTempReady) {
        cpu_temp_init();
    }
    /* With ADON already set, writing it again starts a conversion. */
    ADC1->SR = 0U;
    ADC1->CR2 |= ADC_CR2_ADON;
    uint32_t const start = HAL_GetTick();
    while ((ADC1->SR & ADC_SR_EOC) == 0U) {
        if (HAL_GetTick() - start > 2U) {
            return false;
        }
    }
    float const volts = (float)(ADC1->DR & 0xFFFU) * CPU_TEMP_VDDA / 4096.0f;
    *out = (CPU_TEMP_V25 - volts) / CPU_TEMP_SLOPE_V_PER_C + 25.0f;
    return true;
}

void board_init(void) {
    capture_reset_flags();
    system_clock_config();
    led_init();
}
