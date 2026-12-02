#include "baro.h"
#include "baro_chip.h"

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "task_priorities.h"
#include "supervisor.h"

/* Once a second: pressure and temperature change slowly, and both chips
   are set up for about that rate. */
#define BARO_TASK_PERIOD_MS 1000

static QueueHandle_t baro_queue;

static void baro_task(void *arg) {
    (void)arg;

    /* Registers from its own task, as every module does. */
    BaroSample fallback = {0};
    fallback.status = SENSOR_STATUS_FAILED;
    SupervisorHandle handle = supervisor_register("baro", baro_queue, &fallback, sizeof(fallback),
                                                   pdMS_TO_TICKS(BARO_TASK_PERIOD_MS * 3));

    /* Chip start (baro_chip.h). A failed start lasts until reboot. */
    bool const chipReady = baro_chip_init();

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(BARO_TASK_PERIOD_MS));

        BaroSample sample = {0};
        if (chipReady && baro_chip_read(&sample.pressure_pa, &sample.temperature_c)) {
            sample.status = SENSOR_STATUS_OK;
        } else {
            /* Either init never succeeded, or this tick's read failed --
               never publish a stale sample as OK. */
            sample.status = SENSOR_STATUS_FAILED;
        }

        xQueueOverwrite(baro_queue, &sample);
        supervisor_kick(handle);
    }
}

void baro_start(void) {
    baro_queue = xQueueCreate(1, sizeof(BaroSample));

    /* Seed the queue before anything reads it. */
    BaroSample initial = {0};
    initial.status = SENSOR_STATUS_FAILED;
    xQueueOverwrite(baro_queue, &initial);

    xTaskCreate(baro_task, "baro", configMINIMAL_STACK_SIZE, NULL, TASK_PRIO_SENSORS, NULL);
}

void baro_get_latest(BaroSample *out) {
    xQueuePeek(baro_queue, out, 0);
}
