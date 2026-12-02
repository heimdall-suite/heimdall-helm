#ifndef HELM_BOARD_SERVO_H
#define HELM_BOARD_SERVO_H

/* Servo outputs for lib/servo/servo.c only: pins, timers and the frame
   clock. Included once, by servo.c. */

#include "board_hal.h"

/* OUT1-6 (PA8/PA11/PB6-PB9) from Cleanflight's target.c, not
   bench-confirmed. Default (non-remapped) pins. OUT1/OUT2 share TIM1,
   OUT3-6 share TIM4. In output order: {port, pin, alternate function
   (unused), timer, channel}. */
#define HELM_SERVO_PADS                                                                              \
    {                                                                                                \
        {GPIOA, GPIO_PIN_8, 0, TIM1, TIM_CHANNEL_1},  /* OUT1 */                                 \
        {GPIOA, GPIO_PIN_11, 0, TIM1, TIM_CHANNEL_4}, /* OUT2 */                                 \
        {GPIOB, GPIO_PIN_6, 0, TIM4, TIM_CHANNEL_1},  /* OUT3 */                                 \
        {GPIOB, GPIO_PIN_7, 0, TIM4, TIM_CHANNEL_2},  /* OUT4 */                                 \
        {GPIOB, GPIO_PIN_8, 0, TIM4, TIM_CHANNEL_3},  /* OUT5 */                                 \
        {GPIOB, GPIO_PIN_9, 0, TIM4, TIM_CHANNEL_4},  /* OUT6 */                                 \
    }

/* F1 pins have no alternate-function number. */
#define HELM_SERVO_PIN_AF 0

/* Distinct timers in HELM_SERVO_PADS. */
#define HELM_SERVO_TIMER_COUNT 2

/* Frame clock (#78): TIM1's spare channel 2 (no pin, compare only). TIM1
   is a servo timer, so it already runs at the servo period. */
#define HELM_FRAME_CLOCK_OWN_TIMER 0
#define FRAME_CLOCK_TIMER TIM1
#define FRAME_CLOCK_CCR CCR2
#define FRAME_CLOCK_FLAG TIM_SR_CC2IF
#define FRAME_CLOCK_ENABLE TIM_DIER_CC2IE
#define FRAME_CLOCK_IRQn TIM1_CC_IRQn
#define FRAME_CLOCK_IRQHandler TIM1_CC_IRQHandler

/* Clocks for every pin port and timer above. */
static inline void board_servo_clocks_enable(void) {
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_TIM1_CLK_ENABLE();
    __HAL_RCC_TIM4_CLK_ENABLE();
}

/* Timer clock: TIM1 (APB2 /1) and TIM4 (APB1 /2, doubled) both end up at
   72 MHz. */
static inline uint32_t board_servo_timer_clock_hz(void) {
    return 72000000UL;
}

#endif /* HELM_BOARD_SERVO_H */
