#ifndef HELM_TEST_QUEUE_H
#define HELM_TEST_QUEUE_H

/* PC tests: Helm only uses one-item overwrite queues; fake_rtos.c has
   those. */
#include "FreeRTOS.h"

typedef struct FakeQueue *QueueHandle_t;

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t itemSize);
BaseType_t xQueueOverwrite(QueueHandle_t q, const void *item);
BaseType_t xQueuePeek(QueueHandle_t q, void *item, TickType_t wait);

#endif
