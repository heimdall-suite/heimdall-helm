#ifndef HELM_BOARD_SERVO_H
#define HELM_BOARD_SERVO_H

/* Servo outputs for lib/servo/servo.c only: pins, timers and the frame
   clock. Included once, by servo.c. */

#include "board_hal.h"

/* Pins and timers from Rotorflight's RDMS-NEXUS_XR.config; INAV's NEXUSX
   target agrees, and gives the case labels. Not yet tried on the board.
   S1-S3 TIM3 CH1-3 (AF2), TAIL TIM2 CH1 (AF1), ESC TIM1 CH2 (AF1).
   In output order: {port, pin, alternate function, timer, channel}. */
#define HELM_SERVO_PADS                                                                              \
    {                                                                                                \
        {GPIOB, GPIO_PIN_4, GPIO_AF2_TIM3, TIM3, TIM_CHANNEL_1},  /* S1 */                       \
        {GPIOB, GPIO_PIN_5, GPIO_AF2_TIM3, TIM3, TIM_CHANNEL_2},  /* S2 */                       \
        {GPIOB, GPIO_PIN_0, GPIO_AF2_TIM3, TIM3, TIM_CHANNEL_3},  /* S3 */                       \
        {GPIOA, GPIO_PIN_15, GPIO_AF1_TIM2, TIM2, TIM_CHANNEL_1}, /* TAIL */                     \
        {GPIOA, GPIO_PIN_9, GPIO_AF1_TIM1, TIM1, TIM_CHANNEL_2},  /* ESC */                      \
    }

/* F7 pins take an alternate-function number. */
#define HELM_SERVO_PIN_AF 1

/* Distinct timers in HELM_SERVO_PADS. */
#define HELM_SERVO_TIMER_COUNT 3

/* Frame clock (#78): TIM3's spare channel 4 (no pin, compare only). TIM3
   is a servo timer, so it already runs at the servo period. */
#define HELM_FRAME_CLOCK_OWN_TIMER 0
#define FRAME_CLOCK_TIMER TIM3
#define FRAME_CLOCK_CCR CCR4
#define FRAME_CLOCK_FLAG TIM_SR_CC4IF
#define FRAME_CLOCK_ENABLE TIM_DIER_CC4IE
#define FRAME_CLOCK_IRQn TIM3_IRQn
#define FRAME_CLOCK_IRQHandler TIM3_IRQHandler

/* Clocks for every pin port and timer above. */
static inline void board_servo_clocks_enable(void) {
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_TIM1_CLK_ENABLE();
    __HAL_RCC_TIM2_CLK_ENABLE();
    __HAL_RCC_TIM3_CLK_ENABLE();
}

/* Timer clock: both APB buses are 54 MHz with a /4 divider (board.c), so
   TIM1 (APB2) and TIM2/TIM3 (APB1) all run at twice that, 108 MHz. */
static inline uint32_t board_servo_timer_clock_hz(void) {
    return HAL_RCC_GetPCLK1Freq() * 2UL;
}

#endif /* HELM_BOARD_SERVO_H */
