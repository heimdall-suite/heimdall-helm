#ifndef HELM_BOARD_SERVO_H
#define HELM_BOARD_SERVO_H

/* Servo outputs for lib/servo/servo.c only: pins, timers and the frame
   clock. Included once, by servo.c. */

#include "board_hal.h"

/* Pins and timers (#31), from aoa-boat-controller's pin headers. S3
   (PA0/TIM5_CH1) is bench-confirmed; S4-S10 come from ArduPilot and
   Betaflight agreeing. PA0-PA3 = TIM5_CH1-4, PD12-PD15 = TIM4_CH1-4, both
   AF2. In output order: {port, pin, alternate function, timer, channel}. */
#define HELM_SERVO_PADS                                                                              \
    {                                                                                                \
        {GPIOA, GPIO_PIN_0, GPIO_AF2_TIM5, TIM5, TIM_CHANNEL_1},  /* S3 */                       \
        {GPIOA, GPIO_PIN_1, GPIO_AF2_TIM5, TIM5, TIM_CHANNEL_2},  /* S4 */                       \
        {GPIOA, GPIO_PIN_2, GPIO_AF2_TIM5, TIM5, TIM_CHANNEL_3},  /* S5 */                       \
        {GPIOA, GPIO_PIN_3, GPIO_AF2_TIM5, TIM5, TIM_CHANNEL_4},  /* S6 */                       \
        {GPIOD, GPIO_PIN_12, GPIO_AF2_TIM4, TIM4, TIM_CHANNEL_1}, /* S7 */                       \
        {GPIOD, GPIO_PIN_13, GPIO_AF2_TIM4, TIM4, TIM_CHANNEL_2}, /* S8 */                       \
        {GPIOD, GPIO_PIN_14, GPIO_AF2_TIM4, TIM4, TIM_CHANNEL_3}, /* S9 */                       \
        {GPIOD, GPIO_PIN_15, GPIO_AF2_TIM4, TIM4, TIM_CHANNEL_4}, /* S10 */                      \
    }

/* H7 pins take an alternate-function number. */
#define HELM_SERVO_PIN_AF 1

/* Distinct timers in HELM_SERVO_PADS. */
#define HELM_SERVO_TIMER_COUNT 2

/* Frame clock (#78): TIM3, since TIM4/TIM5 have every channel on a servo.
   Its own timer, so servo.c sets its period and starts it. */
#define HELM_FRAME_CLOCK_OWN_TIMER 1
#define FRAME_CLOCK_TIMER TIM3
#define FRAME_CLOCK_CCR CCR1
#define FRAME_CLOCK_FLAG TIM_SR_CC1IF
#define FRAME_CLOCK_ENABLE TIM_DIER_CC1IE
#define FRAME_CLOCK_IRQn TIM3_IRQn
#define FRAME_CLOCK_IRQHandler TIM3_IRQHandler

/* Clocks for every pin port and timer above, the frame clock included. */
static inline void board_servo_clocks_enable(void) {
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_TIM3_CLK_ENABLE();
    __HAL_RCC_TIM4_CLK_ENABLE();
    __HAL_RCC_TIM5_CLK_ENABLE();
}

/* Timer clock: APB1 (100 MHz, board.c) doubled, because APB1 is divided
   by 2. The same for TIM3, TIM4 and TIM5. */
static inline uint32_t board_servo_timer_clock_hz(void) {
    return HAL_RCC_GetPCLK1Freq() * 2UL;
}

#endif /* HELM_BOARD_SERVO_H */
