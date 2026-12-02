#ifndef HELM_TEST_TASK_H
#define HELM_TEST_TASK_H

/* PC tests: one thread, so a critical section is nothing. Blocking calls
   are where a task's loop waits; fake_rtos.c uses them to run a task for
   a set number of passes (fake_run_task()). */
#include "FreeRTOS.h"

typedef void *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);

#define taskENTER_CRITICAL()
#define taskEXIT_CRITICAL()

BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t prio,
                       TaskHandle_t *handle);
void vTaskDelay(TickType_t ticks);
TickType_t xTaskGetTickCount(void);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait);

#endif
