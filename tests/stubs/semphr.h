#ifndef HELM_TEST_SEMPHR_H
#define HELM_TEST_SEMPHR_H

/* PC tests: one thread, so a mutex is always free. */
#include "FreeRTOS.h"

typedef void *SemaphoreHandle_t;

static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) {
    static int mutex;
    return &mutex;
}

static inline BaseType_t xSemaphoreTake(SemaphoreHandle_t mutex, TickType_t wait) {
    (void)mutex;
    (void)wait;
    return pdTRUE;
}

static inline BaseType_t xSemaphoreGive(SemaphoreHandle_t mutex) {
    (void)mutex;
    return pdTRUE;
}

#endif
