#include "radio_cfg.h"

#include "board_features.h"

/* The radio config task (#76): runs the protocol core away from the
   links. A link's own task (RX for CRSF, S.Port's) only queues the chunk
   it received: a Save takes about a second, and must never hold up the
   servo chain or a link's replies. Reply chunks don't pass through here;
   a link takes them with radio_cfg_take_chunk() when it has room. */

#if HELM_FEATURE_RADIO_CFG

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "task_priorities.h"

#include <string.h>

radio_link_t const radio_cfg_link_crsf = {"crsf", 58U};
radio_link_t const radio_cfg_link_sport = {"sport", 6U};

typedef struct {
    radio_link_t const *link;
    uint8_t len;
    uint8_t data[RADIO_CFG_QUEUE_CHUNK_MAX];
} QueuedChunk;

/* One request is outstanding at a time (spec: the radio asks, Helm
   answers), so a few chunks of room is plenty. */
#define QUEUE_DEPTH 4U

static QueueHandle_t s_queue;

static void radio_cfg_task(void *arg) {
    (void)arg;
    QueuedChunk chunk;
    for (;;) {
        if (xQueueReceive(s_queue, &chunk, portMAX_DELAY) == pdPASS) {
            radio_cfg_handle_chunk(chunk.link, chunk.data, chunk.len);
        }
    }
}

void radio_cfg_start(char const *boardName, char const *fwVersion) {
    radio_cfg_init(boardName, fwVersion);
    s_queue = xQueueCreate(QUEUE_DEPTH, sizeof(QueuedChunk));
    if (s_queue == NULL) {
        return;
    }
    /* Twice the minimum: a Save erases and writes flash from here, which
       goes deep (#91). Lowest priority: nothing waits on a setting. */
    xTaskCreate(radio_cfg_task, "radio_cfg", configMINIMAL_STACK_SIZE * 2, NULL, TASK_PRIO_BACKGROUND, NULL);
}

bool radio_cfg_queue_chunk(radio_link_t const *link, uint8_t const *data, uint8_t len) {
    if (s_queue == NULL || len == 0U) {
        return false;
    }
    QueuedChunk chunk;
    chunk.link = link;
    chunk.len = len < RADIO_CFG_QUEUE_CHUNK_MAX ? len : (uint8_t)RADIO_CFG_QUEUE_CHUNK_MAX;
    memcpy(chunk.data, data, chunk.len);
    return xQueueSend(s_queue, &chunk, 0) == pdPASS;
}

#endif /* HELM_FEATURE_RADIO_CFG */
