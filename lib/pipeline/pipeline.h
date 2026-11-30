#ifndef HELM_PIPELINE_H
#define HELM_PIPELINE_H

#include <stdbool.h>
#include "FreeRTOS.h"
#include "task.h"

/* Wakes between the Input->Mapping->Control->Output->Servo stages (#78).

   A wake carries no data: the woken stage still pulls the latest value
   from the upstream queue, and it runs anyway when nothing wakes it
   within its timeout. So a lost wake, or a wedged upstream stage, only
   delays a stage -- it then picks up whatever fallback the supervisor
   put in the upstream queue. A stage never calls another one directly
   (.docs/architecture/module-architecture.md).

   Built on FreeRTOS task notifications, which collapse: several wakes
   before the stage runs give one pass. */
typedef enum {
    PIPELINE_STAGE_MAPPING,
    PIPELINE_STAGE_CONTROL,
    PIPELINE_STAGE_OUTPUT,
    PIPELINE_STAGE_SERVO,
    PIPELINE_STAGE_COUNT,
} PipelineStage;

/* Longest a chained stage sleeps without a wake: longer than the slowest
   servo frame (20ms), well inside the supervisor's 60ms limit. */
#define PIPELINE_WAKE_TIMEOUT_MS 25

/* Supervisor limit for every stage. */
#define PIPELINE_SUPERVISOR_LIMIT_MS 60

/* Call once from the stage's _start(), before the scheduler runs. */
void pipeline_register(PipelineStage stage, TaskHandle_t task);

/* Wakes a stage, from a task. No effect if it isn't registered. */
void pipeline_wake(PipelineStage stage);

/* Same, from an interrupt at a priority that may call FreeRTOS. */
void pipeline_wake_from_isr(PipelineStage stage);

/* Blocks the calling task until it's woken (true) or the timeout has
   passed (false). */
bool pipeline_wait(uint32_t timeout_ms);

#endif /* HELM_PIPELINE_H */
