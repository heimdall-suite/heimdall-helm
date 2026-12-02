/* PC tests: a FreeRTOS stand-in, plus the supervisor and pipeline calls
   modules make, all doing as little as a single-threaded test needs. */
#include "fake_rtos.h"

#include <setjmp.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "pipeline.h"
#include "queue.h"
#include "supervisor.h"

TickType_t fake_tick;
TaskFunction_t fake_last_task;

static jmp_buf taskExit;
static int passesLeft = -1; /* -1: not inside fake_run_task() */

/* Called where a task's loop blocks. Leaves the task when its passes are
   used up. */
static void block_point(void) {
    if (passesLeft < 0) {
        return;
    }
    if (passesLeft == 0) {
        longjmp(taskExit, 1);
    }
    passesLeft--;
}

void fake_run_task(TaskFunction_t fn, int passes) {
    passesLeft = passes;
    if (setjmp(taskExit) == 0) {
        fn(NULL);
    }
    passesLeft = -1;
}

BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t prio,
                       TaskHandle_t *handle) {
    (void)name;
    (void)stack;
    (void)arg;
    (void)prio;
    fake_last_task = fn;
    if (handle != NULL) {
        *handle = (TaskHandle_t)fn;
    }
    return pdPASS;
}

void vTaskDelay(TickType_t ticks) {
    block_point();
    fake_tick += ticks;
}

TickType_t xTaskGetTickCount(void) {
    return fake_tick;
}

uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait) {
    (void)clear;
    (void)wait;
    block_point();
    return 1U;
}

struct FakeQueue {
    size_t size;
    unsigned char item[];
};

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t itemSize) {
    (void)length;
    QueueHandle_t q = calloc(1, sizeof(*q) + itemSize);
    q->size = itemSize;
    return q;
}

BaseType_t xQueueOverwrite(QueueHandle_t q, const void *item) {
    memcpy(q->item, item, q->size);
    return pdPASS;
}

BaseType_t xQueuePeek(QueueHandle_t q, void *item, TickType_t wait) {
    (void)wait;
    memcpy(item, q->item, q->size);
    return pdPASS;
}

SupervisorHandle supervisor_register(const char *name, QueueHandle_t output_queue, const void *fallback_value,
                                     size_t value_size, TickType_t max_silence_ticks) {
    (void)name;
    (void)output_queue;
    (void)fallback_value;
    (void)value_size;
    (void)max_silence_ticks;
    return 0;
}

void supervisor_kick(SupervisorHandle handle) {
    (void)handle;
}

void supervisor_set_reset_on_wedge(SupervisorHandle handle) {
    (void)handle;
}

void pipeline_register(PipelineStage stage, TaskHandle_t task) {
    (void)stage;
    (void)task;
}

void pipeline_wake(PipelineStage stage) {
    (void)stage;
}

bool pipeline_wait(uint32_t timeout_ms) {
    (void)timeout_ms;
    block_point();
    return true;
}
