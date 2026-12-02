#include "supervisor.h"

#include <stdbool.h>
#include <string.h>
#include "task.h"
#include "task_priorities.h"
#include "board_features.h"

/* board_iwdg_*() only exist with HELM_HAS_IWDG. */
#if HELM_HAS_IWDG
#include "board.h"
#endif

/* Defined in src/main.c, same explicit declaration as servo.c's. */
extern void Error_Handler(void);

/* Sweep period, well inside the shortest module limit (60 ms). */
#define SUPERVISOR_POLL_PERIOD_MS 10

typedef struct {
    const char *name;
    QueueHandle_t output_queue;
    uint8_t fallback_value[SUPERVISOR_MAX_VALUE_BYTES];
    TickType_t max_period_ticks;
    volatile TickType_t last_kick_tick;
    volatile bool reset_on_wedge;
    volatile bool in_use;
} SupervisorEntry;

static SupervisorEntry entries[SUPERVISOR_MAX_MODULES];

SupervisorHandle supervisor_register(const char *name, QueueHandle_t output_queue,
                                      const void *fallback_value, size_t fallback_size,
                                      TickType_t max_period_ticks) {
    if (fallback_size > SUPERVISOR_MAX_VALUE_BYTES) {
        Error_Handler();
        return SUPERVISOR_INVALID_HANDLE;
    }

    SupervisorHandle handle = SUPERVISOR_INVALID_HANDLE;

    /* Modules register from their own tasks, possibly at the same time. */
    taskENTER_CRITICAL();
    for (int i = 0; i < SUPERVISOR_MAX_MODULES; i++) {
        if (!entries[i].in_use) {
            entries[i].name = name;
            entries[i].output_queue = output_queue;
            memcpy(entries[i].fallback_value, fallback_value, fallback_size);
            entries[i].max_period_ticks = max_period_ticks;
            entries[i].last_kick_tick = xTaskGetTickCount();
            entries[i].in_use = true;
            handle = i;
            break;
        }
    }
    taskEXIT_CRITICAL();

    if (handle == SUPERVISOR_INVALID_HANDLE) {
        Error_Handler();
    }
    return handle;
}

void supervisor_kick(SupervisorHandle handle) {
    if (handle < 0 || handle >= SUPERVISOR_MAX_MODULES) {
        return;
    }
    /* One aligned 32-bit store: atomic on Cortex-M. */
    entries[handle].last_kick_tick = xTaskGetTickCount();
}

void supervisor_set_reset_on_wedge(SupervisorHandle handle) {
    if (handle < 0 || handle >= SUPERVISOR_MAX_MODULES) {
        return;
    }
    entries[handle].reset_on_wedge = true;
}

static void supervisor_task(void *arg) {
    (void)arg;

#if HELM_HAS_IWDG
    /* Started here (#5): once running the watchdog can't be stopped, so it
       starts in the task that feeds it. */
    board_iwdg_init();
#endif

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(SUPERVISOR_POLL_PERIOD_MS));

        bool feed = true;
        TickType_t now = xTaskGetTickCount();
        for (int i = 0; i < SUPERVISOR_MAX_MODULES; i++) {
            if (!entries[i].in_use) {
                continue;
            }
            if ((TickType_t)(now - entries[i].last_kick_tick) > entries[i].max_period_ticks) {
                xQueueOverwrite(entries[i].output_queue, entries[i].fallback_value);
                if (entries[i].reset_on_wedge) {
                    feed = false;
                }
            }
        }

#if HELM_HAS_IWDG
        /* Feed only after a complete sweep: proof this task is still running,
           not just that an interrupt fired. If it stops, or a crash hook halts
           with interrupts off, the watchdog resets the board. */
        if (feed) {
            board_iwdg_refresh();
        }
#else
        (void)feed;
#endif
    }
}

void supervisor_start(void) {
    xTaskCreate(supervisor_task, "supervisor", configMINIMAL_STACK_SIZE, NULL,
                TASK_PRIO_SUPERVISOR, NULL);
}
