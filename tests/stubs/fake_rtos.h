#ifndef HELM_TEST_FAKE_RTOS_H
#define HELM_TEST_FAKE_RTOS_H

/* PC tests: control over the fake FreeRTOS in fake_rtos.c. */
#include "task.h"

/* The tick count; tests set it to move time. vTaskDelay() advances it. */
extern TickType_t fake_tick;

/* Runs a task function for `passes` passes of its loop: the blocking call
   at the top of the loop (vTaskDelay, ulTaskNotifyTake, pipeline_wait)
   returns `passes` times and then leaves the task. */
void fake_run_task(TaskFunction_t fn, int passes);

/* The last task xTaskCreate() was given, so a test can run it. */
extern TaskFunction_t fake_last_task;

#endif
