#include "servo.h"

#include <string.h>
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "task_priorities.h"
#include "supervisor.h"
#include "pipeline.h"
#include "output.h"

#include "board_servo.h"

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
static TaskHandle_t volatile frameListener; /* servo_set_frame_listener() */

/* Frame clock (#78): a timer compare this long before every frame edge
   wakes Control -> Output -> Servo, so the frame carries the freshest
   input. Must be longer than the chain takes; `diag frame` measures it.
   If the chain is late the frame just repeats the previous pulse. Which
   timer and channel: board_servo.h. */
#define SERVO_FRAME_LEAD_US 1000U

static ServoFrameStats frameStats;

typedef struct {
    GPIO_TypeDef *port;
    uint16_t pin;
    uint32_t alternate; /* only with HELM_SERVO_PIN_AF */
    TIM_TypeDef *timer;
    uint32_t channel;
} ServoPadConfig;

/* Pins and timers per output, from the board (board_servo.h). */
static const ServoPadConfig padConfigs[HELM_SERVO_COUNT] = HELM_SERVO_PADS;

typedef struct {
    TIM_TypeDef *instance;
    TIM_HandleTypeDef handle;
} ServoTimer;

/* Zero-initialised, which matters for fields a timer doesn't use but its
   handle still holds (e.g. TIM1's RepetitionCounter). */
static ServoTimer servoTimers[HELM_SERVO_TIMER_COUNT];
static uint8_t servoTimerCount;
static TIM_HandleTypeDef *slotTimerHandle[HELM_SERVO_COUNT];

static QueueHandle_t servo_queue;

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

    if (servoTimerCount >= HELM_SERVO_TIMER_COUNT) {
        Error_Handler();
    }

    ServoTimer *timer = &servoTimers[servoTimerCount++];
    timer->instance = instance;

    uint32_t const prescaler = (board_servo_timer_clock_hz() / 1000000UL) - 1UL; /* 1 tick == 1us */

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

    GPIO_InitTypeDef gpioInit = {0};
    gpioInit.Pin = pad->pin;
    gpioInit.Mode = GPIO_MODE_AF_PP;
    gpioInit.Pull = GPIO_NOPULL;
    gpioInit.Speed = GPIO_SPEED_FREQ_LOW;
#if HELM_SERVO_PIN_AF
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
    board_servo_clocks_enable();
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
#if HELM_FRAME_CLOCK_OWN_TIMER
    FRAME_CLOCK_TIMER->PSC = (board_servo_timer_clock_hz() / 1000000UL) - 1UL;
    FRAME_CLOCK_TIMER->ARR = servoPeriodUs - 1U;
    timer_stop_and_zero(FRAME_CLOCK_TIMER);
#endif
    FRAME_CLOCK_TIMER->FRAME_CLOCK_CCR = servoPeriodUs - SERVO_FRAME_LEAD_US;

    for (uint8_t i = 0; i < servoTimerCount; i++) {
        timer_stop_and_zero(servoTimers[i].instance);
    }

    uint32_t const primask = __get_PRIMASK();
    __disable_irq();
#if HELM_FRAME_CLOCK_OWN_TIMER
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
        TaskHandle_t const l = frameListener;
        if (l != NULL) {
            xTaskNotifyGive(l);
        }
    }
}

uint32_t servo_frame_period_us(void) {
    return servoPeriodUs;
}

void servo_set_frame_listener(TaskHandle_t task) {
    frameListener = task;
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
