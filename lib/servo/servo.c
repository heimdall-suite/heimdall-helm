#include "servo.h"

#include <string.h>
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "task_priorities.h"
#include "supervisor.h"
#include "pipeline.h"
#include "output.h"

#if defined(STM32H7)
#include "stm32h7xx_hal.h"
#elif defined(STM32F1)
#include "stm32f1xx_hal.h"
#else
#error "servo.c needs a HAL include for this chip family"
#endif

#if HELM_FEATURE_PARAMS_PERSIST
#include "params.h"
#endif

/* Defined in src/main.c. */
extern void Error_Handler(void);

/* Runs when Output has published (#78): the compare registers are
   preloaded, so what it writes goes out at the next frame. */

/* Frame rate 50 Hz, or 250/333 Hz if `servo.rate` says so (#31), with the
   pulse width in microseconds via ARR/CCR. 333 Hz is a flat 3 ms frame, as
   digital servo specs state it. Before Output has sent a real value, each
   output sends no pulses (#80): after a reset without a link, center would
   be half throttle on a one-way ESC. */
#define SERVO_PWM_PERIOD_50HZ_US 20000U
#define SERVO_PWM_PERIOD_250HZ_US 4000U
#define SERVO_PWM_PERIOD_333HZ_US 3000U
#define SERVO_PWM_NO_PULSE_US 0U

static uint32_t servoPeriodUs;

/* Frame clock (#78): a timer compare this long before every frame edge
   wakes Control -> Output -> Servo, so the frame carries the freshest
   input. Must be longer than the chain takes; `diag frame` measures it.
   If the chain is late the frame just repeats the previous pulse.

   matek_h743 uses TIM3, since TIM4/TIM5 have every channel on a servo.
   afroflight32 uses TIM1's own spare channel 2 (no pin: compare only). */
#define SERVO_FRAME_LEAD_US 1000U
#if defined(STM32H7)
#define FRAME_CLOCK_TIMER TIM3
#define FRAME_CLOCK_CCR CCR1
#define FRAME_CLOCK_FLAG TIM_SR_CC1IF
#define FRAME_CLOCK_ENABLE TIM_DIER_CC1IE
#define FRAME_CLOCK_IRQn TIM3_IRQn
#define FRAME_CLOCK_IRQHandler TIM3_IRQHandler
#elif defined(STM32F1)
#define FRAME_CLOCK_TIMER TIM1
#define FRAME_CLOCK_CCR CCR2
#define FRAME_CLOCK_FLAG TIM_SR_CC2IF
#define FRAME_CLOCK_ENABLE TIM_DIER_CC2IE
#define FRAME_CLOCK_IRQn TIM1_CC_IRQn
#define FRAME_CLOCK_IRQHandler TIM1_CC_IRQHandler
#endif

static ServoFrameStats frameStats;

/* Distinct timers the pin table uses: TIM4+TIM5 on matek_h743, TIM1+TIM4
   on afroflight32. Check enable_timer_clock()/timer_clock_hz() before
   adding a third. */
#define SERVO_MAX_TIMERS 2

typedef struct {
    GPIO_TypeDef *port;
    uint16_t pin;
    uint32_t alternate; /* unused on F1, which has no per-pin AF */
    TIM_TypeDef *timer;
    uint32_t channel;
} ServoPadConfig;

/* Pins and timers (#31), from aoa-boat-controller's pin headers.
   matek_h743: S3 (PA0/TIM5_CH1) is bench-confirmed; S4-S10 come from
   ArduPilot and Betaflight agreeing. PA0-PA3 = TIM5_CH1-4, PD12-PD15 =
   TIM4_CH1-4, both AF2. S3-S6 share TIM5, S7-S10 share TIM4. */
#if defined(STM32H7)
static const ServoPadConfig padConfigs[HELM_SERVO_COUNT] = {
    {GPIOA, GPIO_PIN_0, GPIO_AF2_TIM5, TIM5, TIM_CHANNEL_1},  /* S3 */
    {GPIOA, GPIO_PIN_1, GPIO_AF2_TIM5, TIM5, TIM_CHANNEL_2},  /* S4 */
    {GPIOA, GPIO_PIN_2, GPIO_AF2_TIM5, TIM5, TIM_CHANNEL_3},  /* S5 */
    {GPIOA, GPIO_PIN_3, GPIO_AF2_TIM5, TIM5, TIM_CHANNEL_4},  /* S6 */
    {GPIOD, GPIO_PIN_12, GPIO_AF2_TIM4, TIM4, TIM_CHANNEL_1}, /* S7 */
    {GPIOD, GPIO_PIN_13, GPIO_AF2_TIM4, TIM4, TIM_CHANNEL_2}, /* S8 */
    {GPIOD, GPIO_PIN_14, GPIO_AF2_TIM4, TIM4, TIM_CHANNEL_3}, /* S9 */
    {GPIOD, GPIO_PIN_15, GPIO_AF2_TIM4, TIM4, TIM_CHANNEL_4}, /* S10 */
};
#elif defined(STM32F1)
/* afroflight32: OUT1-6 (PA8/PA11/PB6-PB9) from cleanflight's target.c, not
   bench-confirmed. Default (non-remapped) pins. OUT1/OUT2 share TIM1,
   OUT3-6 share TIM4. */
static const ServoPadConfig padConfigs[HELM_SERVO_COUNT] = {
    {GPIOA, GPIO_PIN_8, 0, TIM1, TIM_CHANNEL_1},  /* OUT1 */
    {GPIOA, GPIO_PIN_11, 0, TIM1, TIM_CHANNEL_4}, /* OUT2 */
    {GPIOB, GPIO_PIN_6, 0, TIM4, TIM_CHANNEL_1},  /* OUT3 */
    {GPIOB, GPIO_PIN_7, 0, TIM4, TIM_CHANNEL_2},  /* OUT4 */
    {GPIOB, GPIO_PIN_8, 0, TIM4, TIM_CHANNEL_3},  /* OUT5 */
    {GPIOB, GPIO_PIN_9, 0, TIM4, TIM_CHANNEL_4},  /* OUT6 */
};
#else
#error "servo.c needs a padConfigs[] table for this chip family -- see matek_h743/afroflight32's own for the shape"
#endif

typedef struct {
    TIM_TypeDef *instance;
    TIM_HandleTypeDef handle;
} ServoTimer;

/* Zero-initialised, which matters for fields a timer doesn't use but its
   handle still holds (e.g. TIM1's RepetitionCounter). */
static ServoTimer servoTimers[SERVO_MAX_TIMERS];
static uint8_t servoTimerCount;
static TIM_HandleTypeDef *slotTimerHandle[HELM_SERVO_COUNT];

static QueueHandle_t servo_queue;

/* Clock for each timer in padConfigs[]; an unknown one is a bug. */
static void enable_timer_clock(TIM_TypeDef *instance) {
    if (instance == TIM4) {
        __HAL_RCC_TIM4_CLK_ENABLE();
#if defined(STM32H7)
    } else if (instance == TIM5) {
        __HAL_RCC_TIM5_CLK_ENABLE();
#elif defined(STM32F1)
    } else if (instance == TIM1) {
        __HAL_RCC_TIM1_CLK_ENABLE();
#endif
    } else {
        Error_Handler();
    }
}

/* Clock for each GPIO port in padConfigs[]; safe to call more than once. */
static void enable_gpio_port_clock(GPIO_TypeDef *port) {
    if (port == GPIOA) {
        __HAL_RCC_GPIOA_CLK_ENABLE();
#if defined(STM32H7)
    } else if (port == GPIOD) {
        __HAL_RCC_GPIOD_CLK_ENABLE();
#elif defined(STM32F1)
    } else if (port == GPIOB) {
        __HAL_RCC_GPIOB_CLK_ENABLE();
#endif
    } else {
        Error_Handler();
    }
}

/* Timer clock. matek_h743: read from the clock tree (200 MHz, board.c);
   the *2 is because APB1 is divided by 2, which doubles the timer clock.
   afroflight32: TIM1 (APB2 /1) and TIM4 (APB1 /2, doubled) both end up at
   72 MHz. */
static uint32_t timer_clock_hz(TIM_TypeDef *instance) {
    (void)instance;
#if defined(STM32H7)
    return HAL_RCC_GetPCLK1Freq() * 2UL;
#elif defined(STM32F1)
    return 72000000UL;
#endif
}

/* Returns the one handle for this timer, creating it the first time. Never
   one handle per channel: a second HAL_TIM_PWM_Init() on a timer resets
   the channels already configured on it, a bug aoa-boat-controller hit
   (see #31). */
static TIM_HandleTypeDef *find_or_create_timer(TIM_TypeDef *instance) {
    for (uint8_t i = 0; i < servoTimerCount; i++) {
        if (servoTimers[i].instance == instance) {
            return &servoTimers[i].handle;
        }
    }

    if (servoTimerCount >= SERVO_MAX_TIMERS) {
        Error_Handler();
    }

    ServoTimer *timer = &servoTimers[servoTimerCount++];
    timer->instance = instance;

    enable_timer_clock(instance);

    uint32_t const prescaler = (timer_clock_hz(instance) / 1000000UL) - 1UL; /* 1 tick == 1us */

    timer->handle.Instance = instance;
    timer->handle.Init.Prescaler = prescaler;
    timer->handle.Init.CounterMode = TIM_COUNTERMODE_UP;
    timer->handle.Init.Period = servoPeriodUs - 1U; /* one rate for every timer this boot */
    timer->handle.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    timer->handle.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
    if (HAL_TIM_PWM_Init(&timer->handle) != HAL_OK) {
        Error_Handler();
    }

    return &timer->handle;
}

/* Configures one output's pin and PWM channel, without starting it. */
static void configure_slot(uint8_t slot) {
    const ServoPadConfig *pad = &padConfigs[slot];

    enable_gpio_port_clock(pad->port);

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = pad->pin;
    gpioInit.Mode = GPIO_MODE_AF_PP;
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
#if defined(STM32H7)
    gpioInit.Alternate = pad->alternate;
#endif
    HAL_GPIO_Init(pad->port, &gpioInit);

    TIM_HandleTypeDef *timerHandle = find_or_create_timer(pad->timer);
    slotTimerHandle[slot] = timerHandle;

    TIM_OC_InitTypeDef ocInit = {0};
    ocInit.OCMode = TIM_OCMODE_PWM1;
    ocInit.Pulse = SERVO_PWM_NO_PULSE_US;
    ocInit.OCPolarity = TIM_OCPOLARITY_HIGH;
    ocInit.OCFastMode = TIM_OCFAST_DISABLE;
    if (HAL_TIM_PWM_ConfigChannel(timerHandle, &ocInit, pad->channel) != HAL_OK) {
        Error_Handler();
    }
}

/* Configure every channel first, then start the timers (#31), so no
   timer starts with only some of its channels set up. */
static void servo_hw_init(void) {
    for (uint8_t i = 0; i < HELM_SERVO_COUNT; i++) {
        configure_slot(i);
    }
    for (uint8_t i = 0; i < HELM_SERVO_COUNT; i++) {
        if (HAL_TIM_PWM_Start(slotTimerHandle[i], padConfigs[i].channel) != HAL_OK) {
            Error_Handler();
        }
    }
}

static void timer_stop_and_zero(TIM_TypeDef *timer) {
    timer->CR1 &= ~TIM_CR1_CEN;
    timer->EGR = TIM_EGR_UG; /* zeroes the counter and the prescaler */
    timer->SR = 0U;
}

/* Restarts every servo timer and the frame clock together, so one lead
   time is right for all of them (#78). They share a clock source, so they
   stay in phase. No output has a pulse yet, so none is cut short. */
static void start_timers_in_phase(void) {
#if defined(STM32H7)
    __HAL_RCC_TIM3_CLK_ENABLE();
    FRAME_CLOCK_TIMER->PSC = (timer_clock_hz(FRAME_CLOCK_TIMER) / 1000000UL) - 1UL;
    FRAME_CLOCK_TIMER->ARR = servoPeriodUs - 1U;
    timer_stop_and_zero(FRAME_CLOCK_TIMER);
#endif
    FRAME_CLOCK_TIMER->FRAME_CLOCK_CCR = servoPeriodUs - SERVO_FRAME_LEAD_US;

    for (uint8_t i = 0; i < servoTimerCount; i++) {
        timer_stop_and_zero(servoTimers[i].instance);
    }

    uint32_t const primask = __get_PRIMASK();
    __disable_irq();
#if defined(STM32H7)
    FRAME_CLOCK_TIMER->CR1 |= TIM_CR1_CEN;
#endif
    for (uint8_t i = 0; i < servoTimerCount; i++) {
        servoTimers[i].instance->CR1 |= TIM_CR1_CEN;
    }
    __set_PRIMASK(primask);
}

/* Called from servo_task, so the scheduler is running before the first
   interrupt can wake a task. */
static void frame_clock_enable(void) {
    FRAME_CLOCK_TIMER->SR = ~FRAME_CLOCK_FLAG;
    FRAME_CLOCK_TIMER->DIER |= FRAME_CLOCK_ENABLE;
    HAL_NVIC_SetPriority(FRAME_CLOCK_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(FRAME_CLOCK_IRQn);
}

void FRAME_CLOCK_IRQHandler(void) {
    if ((FRAME_CLOCK_TIMER->SR & FRAME_CLOCK_FLAG) != 0U) {
        FRAME_CLOCK_TIMER->SR = ~FRAME_CLOCK_FLAG; /* rc_w0: clears only this one */
        pipeline_wake_from_isr(PIPELINE_STAGE_CONTROL);
    }
}

/* Time from the compare to the last register write, on the frame clock
   itself. Only meaningful for a pass the chain woke. */
static void note_frame_time(bool woken) {
    uint32_t const took = (FRAME_CLOCK_TIMER->CNT + SERVO_FRAME_LEAD_US) % servoPeriodUs;
    taskENTER_CRITICAL();
    if (!woken) {
        frameStats.timeouts++;
    } else {
        frameStats.frames++;
        if (took > frameStats.max_us) {
            frameStats.max_us = took;
        }
        if (took >= SERVO_FRAME_LEAD_US) {
            frameStats.late++;
        }
    }
    taskEXIT_CRITICAL();
}

void servo_frame_stats(ServoFrameStats *out, bool reset) {
    taskENTER_CRITICAL();
    *out = frameStats;
    if (reset) {
        frameStats = (ServoFrameStats){0};
    }
    out->lead_us = SERVO_FRAME_LEAD_US;
    out->phase_us = servoTimerCount > 1U
                        ? (int32_t)servoTimers[1].instance->CNT - (int32_t)servoTimers[0].instance->CNT
                        : 0;
    taskEXIT_CRITICAL();
}

static void servo_hw_write(uint8_t slot, uint16_t pulse_us) {
    __HAL_TIM_SET_COMPARE(slotTimerHandle[slot], padConfigs[slot].channel, pulse_us);
}

static void servo_task(void *arg) {
    (void)arg;

    ServoFrame fallback = {0};
    fallback.status = RX_STATUS_FAILSAFE;
    for (uint8_t i = 0; i < HELM_SERVO_COUNT; i++) {
        fallback.servos[i] = SERVO_PWM_NO_PULSE_US;
    }
    SupervisorHandle handle = supervisor_register("servo", servo_queue, &fallback,
                                                   sizeof(fallback),
                                                   pdMS_TO_TICKS(PIPELINE_SUPERVISOR_LIMIT_MS));
    /* Nothing reads servo_queue's fallback back into the timers, so a
       wedged servo task can only be made safe by a reset (#80). */
    supervisor_set_reset_on_wedge(handle);

    frame_clock_enable();

    for (;;) {
        bool const woken = pipeline_wait(PIPELINE_WAKE_TIMEOUT_MS);

        OutputFrame in;
        output_get_latest(&in);

        ServoFrame out;
        memcpy(out.servos, in.servos, sizeof(out.servos));
        out.status = in.status;

        for (uint8_t i = 0; i < HELM_SERVO_COUNT; i++) {
            servo_hw_write(i, out.servos[i]);
        }
        note_frame_time(woken);

        xQueueOverwrite(servo_queue, &out);
        supervisor_kick(handle);
    }
}

void servo_start(void) {
    /* The frame rate, before any timer is set up: one for every timer, read
       once (reboot-only). */
#if HELM_FEATURE_PARAMS_PERSIST
    uint32_t servoRate = SERVO_RATE_50HZ;
    param_get_u32(PARAM_SERVO_RATE, &servoRate);
    if (servoRate == SERVO_RATE_333HZ) {
        servoPeriodUs = SERVO_PWM_PERIOD_333HZ_US;
    } else if (servoRate == SERVO_RATE_250HZ) {
        servoPeriodUs = SERVO_PWM_PERIOD_250HZ_US;
    } else {
        /* 50 Hz, or any unknown value: the rate every servo tolerates. */
        servoPeriodUs = SERVO_PWM_PERIOD_50HZ_US;
    }
#else
    servoPeriodUs = SERVO_PWM_PERIOD_50HZ_US;
#endif

    servo_queue = xQueueCreate(1, sizeof(ServoFrame));

    /* Seed the queue: `diag pipeline` reads it. */
    ServoFrame initial = {0};
    initial.status = RX_STATUS_FAILSAFE;
    for (uint8_t i = 0; i < HELM_SERVO_COUNT; i++) {
        initial.servos[i] = SERVO_PWM_NO_PULSE_US;
    }
    xQueueOverwrite(servo_queue, &initial);

    servo_hw_init();
    start_timers_in_phase();

    TaskHandle_t task = NULL;
    xTaskCreate(servo_task, "servo", configMINIMAL_STACK_SIZE, NULL,
                TASK_PRIO_FLIGHT, &task);
    pipeline_register(PIPELINE_STAGE_SERVO, task);
}

void servo_get_latest(ServoFrame *out) {
    xQueuePeek(servo_queue, out, 0);
}
