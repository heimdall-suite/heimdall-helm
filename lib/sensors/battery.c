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
#if HELM_FEATURE_PARAMS_PERSIST
#include "params.h"
#endif

#define ADC_VREF_VOLTS 3.3f
#define ADC_MAX_COUNTS 4095.0f /* 12-bit, as each board's board_battery_adc_init() sets */

#define BATTERY_TASK_PERIOD_MS 500 /* changes slowly */

_Static_assert(HELM_BATTERY_VOLTAGE_COUNT >= 1 && HELM_BATTERY_VOLTAGE_COUNT <= BATTERY_MAX_VOLTAGES,
               "HELM_BATTERY_VOLTAGE_COUNT must be 1..BATTERY_MAX_VOLTAGES");

static char const *const kNames[HELM_BATTERY_VOLTAGE_COUNT] = HELM_BATTERY_VOLTAGE_NAMES;
static float const kScales[HELM_BATTERY_VOLTAGE_COUNT] = HELM_BATTERY_VOLTAGE_SCALES;

static QueueHandle_t battery_queue;

static float adc_raw_to_volts(uint16_t raw) {
    return ((float)raw / ADC_MAX_COUNTS) * ADC_VREF_VOLTS;
}

/* battery.input, read each pass so a change applies at once. An index the
   board doesn't have (a record from another board) falls back to 0. */
static uint8_t selected_input(void) {
    uint32_t input = 0;
#if HELM_FEATURE_PARAMS_PERSIST
    param_get_u32(PARAM_BATTERY_INPUT, &input);
#endif
    return input < HELM_BATTERY_VOLTAGE_COUNT ? (uint8_t)input : 0U;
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

        BatterySample sample = {0};
        sample.voltage_count = HELM_BATTERY_VOLTAGE_COUNT;
        for (uint8_t i = 0; i < HELM_BATTERY_VOLTAGE_COUNT; i++) {
            sample.voltages_v[i] = adc_raw_to_volts(board_battery_adc_read_voltage_raw(i)) * kScales[i];
        }
        sample.voltage_v = sample.voltages_v[selected_input()];
#if HELM_BATTERY_HAS_CURRENT
        sample.current_a = adc_raw_to_volts(board_battery_adc_read_current_raw()) * HELM_BATTERY_CURRENT_SCALE;
        sample.has_current = true;
#endif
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

char const *battery_voltage_name(uint8_t index) {
    return index < HELM_BATTERY_VOLTAGE_COUNT ? kNames[index] : "?";
}

#endif /* HELM_HAS_BATTERY_SENSE */
