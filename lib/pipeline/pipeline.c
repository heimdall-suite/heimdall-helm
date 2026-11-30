#include "pipeline.h"

static TaskHandle_t stageTasks[PIPELINE_STAGE_COUNT];

void pipeline_register(PipelineStage stage, TaskHandle_t task) {
    stageTasks[stage] = task;
}

void pipeline_wake(PipelineStage stage) {
    if (stageTasks[stage] != NULL) {
        xTaskNotifyGive(stageTasks[stage]);
    }
}

void pipeline_wait(uint32_t timeout_ms) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(timeout_ms));
}
