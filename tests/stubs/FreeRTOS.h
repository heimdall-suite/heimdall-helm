#ifndef HELM_TEST_FREERTOS_H
#define HELM_TEST_FREERTOS_H

/* PC tests: the FreeRTOS types and macros Helm's code uses. One thread,
   a tick of 1 ms. The functions are in fake_rtos.c. */
#include <stddef.h> /* the real FreeRTOS.h brings NULL and size_t */
#include <stdint.h>

typedef uint32_t TickType_t;
typedef long BaseType_t;
typedef unsigned long UBaseType_t;

#define pdFALSE ((BaseType_t)0)
#define pdTRUE ((BaseType_t)1)
#define pdPASS pdTRUE
#define portMAX_DELAY ((TickType_t)0xFFFFFFFFU)
#define portTICK_PERIOD_MS 1U
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define configMINIMAL_STACK_SIZE 128U

#endif
