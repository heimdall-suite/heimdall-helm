#include "battery.h"

#include "board_features.h"

/* Empty on a board without board_battery_adc_*() (board.h). */
#if HELM_HAS_BATTERY_SENSE

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "task_priorities.h"
#include "supervisor.h"
#include "board.h"

/* Scale factors of matek_h743's power board, from aoa-boat-controller:
   - voltage 21.0, checked against a 9.85 V battery (11.0, used by other
     Matek H743 variants, read about half)
   - current 66.7, from Matek's manual, not checked against a known load
   A second board with sensing would make these per-board facts. */
#define H743_VBAT_DIVIDER_SCALE 21.0f
#define H743_BATT_CURR_SCALE 66.7f
#define ADC_VREF_VOLTS 3.3f
#define ADC_MAX_COUNTS 4095.0f /* 12-bit, matches board_battery_adc_init()'s ADC_RESOLUTION_12B */

#define BATTERY_TASK_PERIOD_MS 500 /* changes slowly */

static QueueHandle_t battery_queue;

static float adc_raw_to_volts(uint16_t raw) {
    return ((float)raw / ADC_MAX_COUNTS) * ADC_VREF_VOLTS;
}

static void battery_task(void *arg) {
    (void)arg;

    BatterySample fallback = {0};
    fallback.status = SENSOR_STATUS_FAILED;
    SupervisorHandle handle = supervisor_register("battery", battery_queue, &fallback, sizeof(fallback),
                                                    pdMS_TO_TICKS(BATTERY_TASK_PERIOD_MS * 3));

    board_battery_adc_init();

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(BATTERY_TASK_PERIOD_MS));

        BatterySample sample;
        sample.voltage_v = adc_raw_to_volts(board_battery_adc_read_vbat_raw()) * H743_VBAT_DIVIDER_SCALE;
        sample.current_a = adc_raw_to_volts(board_battery_adc_read_curr_raw()) * H743_BATT_CURR_SCALE;
        sample.status = SENSOR_STATUS_OK;

        xQueueOverwrite(battery_queue, &sample);
        supervisor_kick(handle);
    }
}

void battery_start(void) {
    battery_queue = xQueueCreate(1, sizeof(BatterySample));

    BatterySample initial = {0};
    initial.status = SENSOR_STATUS_FAILED;
    xQueueOverwrite(battery_queue, &initial);

    /* Four times the minimum stack: the ADC init runs on this task and goes
       several HAL calls deep. With the minimum it overflowed and halted the
       board before anything ran. */
    xTaskCreate(battery_task, "battery", configMINIMAL_STACK_SIZE * 4, NULL, TASK_PRIO_SENSORS, NULL);
}

void battery_get_latest(BatterySample *out) {
    xQueuePeek(battery_queue, out, 0);
}

#endif /* HELM_HAS_BATTERY_SENSE */
