#include "mag.h"

#include "board_features.h"

/* Empty on a board without an external I2C bus (board_ext_i2c_*()). */
#if HELM_HAS_EXT_I2C

#include <string.h>
#include "FreeRTOS.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"
#include "task_priorities.h"
#include "supervisor.h"
#include "board.h"
#include "ist8310.h"
#if HELM_FEATURE_PARAMS_PERSIST
#include "params.h"
#endif

/* 50 Hz: each pass reads the measurement the last one started, then
   starts the next. Nothing uses the compass yet; heading wouldn't need
   more. */
#define MAG_TASK_PERIOD_MS 20

/* Misses in a row before the chip counts as lost: 100 ms. One or two
   come from `diag i2c` holding the bus. */
#define MAG_LOST_MISSES 5

/* While the chip is missing: look for it this often. */
#define MAG_SEARCH_PERIOD_MS 1000

#define MAG_RESET_SETTLE_MS 10

static QueueHandle_t mag_queue;
/* The external bus is shared by this task and `diag i2c` (the CLI task). */
static SemaphoreHandle_t busMutex;
static uint8_t busPort = 0xFFU; /* PARAM_PORT_UNSET */
static bool busReady;

static MagCounters counters;

/* Under busMutex. The bus is set up once, on the first port that works. */
static bool bus_init(uint8_t port) {
    if (!busReady) {
        busReady = board_ext_i2c_init(port);
        busPort = busReady ? port : 0xFFU;
    }
    return busReady && busPort == port;
}

/* Looks for the chip on all four addresses it can have. 0 if none. */
static uint8_t find_chip(void) {
    for (uint8_t addr = IST8310_ADDR_FIRST; addr <= IST8310_ADDR_LAST; addr++) {
        xSemaphoreTake(busMutex, portMAX_DELAY);
        bool const reset = ist8310_reset(addr);
        xSemaphoreGive(busMutex);
        if (!reset) {
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(MAG_RESET_SETTLE_MS));
        xSemaphoreTake(busMutex, portMAX_DELAY);
        bool const ok = ist8310_configure(addr) && ist8310_trigger(addr);
        xSemaphoreGive(busMutex);
        if (ok) {
            return addr;
        }
    }
    return 0;
}

static void mag_task(void *arg) {
    (void)arg;

    MagSample fallback = {0};
    fallback.status = SENSOR_STATUS_FAILED;
    SupervisorHandle handle = supervisor_register("mag", mag_queue, &fallback, sizeof(fallback),
                                                   pdMS_TO_TICKS(MAG_SEARCH_PERIOD_MS * 3));

#if HELM_FEATURE_PARAMS_PERSIST
    /* Bind only `source = direct` with a chip this driver knows, on a
       port with an external I2C bus. Anything else stays FAILED. */
    uint32_t source = PARAM_PORT_SOURCE_NONE;
    uint32_t port = PARAM_PORT_UNSET;
    uint32_t protocol = MAG_PROTOCOL_IST8310;
    param_get_u32(PARAM_MAG_SOURCE, &source);
    param_get_u32(PARAM_MAG_PORT, &port);
    param_get_u32(PARAM_MAG_PROTOCOL, &protocol);

    if (source == PARAM_PORT_SOURCE_DIRECT && protocol == MAG_PROTOCOL_IST8310 && port < 0xFFU) {
        xSemaphoreTake(busMutex, portMAX_DELAY);
        counters.bound = bus_init((uint8_t)port);
        xSemaphoreGive(busMutex);
    }
#endif

    MagSample sample = fallback;
    uint8_t addr = 0;
    uint8_t misses = 0;
    TickType_t lastSearch = xTaskGetTickCount() - pdMS_TO_TICKS(MAG_SEARCH_PERIOD_MS);

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(MAG_TASK_PERIOD_MS));

        if (counters.bound && addr == 0 &&
            xTaskGetTickCount() - lastSearch >= pdMS_TO_TICKS(MAG_SEARCH_PERIOD_MS)) {
            lastSearch = xTaskGetTickCount();
            addr = find_chip();
            if (addr != 0) {
                counters.found++;
                misses = 0;
            }
        } else if (addr != 0) {
            float field[3];
            xSemaphoreTake(busMutex, portMAX_DELAY);
            Ist8310Read const result = ist8310_read(addr, field);
            /* Start the next one, also after a miss: a lost trigger would
               otherwise never be repeated. */
            (void)ist8310_trigger(addr);
            xSemaphoreGive(busMutex);

            if (result == IST8310_READ_OK) {
                memcpy(sample.field_ut, field, sizeof(field));
                sample.status = SENSOR_STATUS_OK;
                counters.reads_ok++;
                misses = 0;
            } else {
                counters.misses++;
                misses++;
                if (misses >= MAG_LOST_MISSES) {
                    /* Unplugged or stuck: never keep the last value as if
                       it were current. Look for it again from scratch. */
                    memset(&sample, 0, sizeof(sample));
                    sample.status = SENSOR_STATUS_FAILED;
                    addr = 0;
                    lastSearch = xTaskGetTickCount();
                } else if (sample.status == SENSOR_STATUS_OK) {
                    sample.status = SENSOR_STATUS_STALE;
                }
            }
        }
        counters.addr = addr;

        xQueueOverwrite(mag_queue, &sample);
        supervisor_kick(handle);
    }
}

void mag_start(void) {
    mag_queue = xQueueCreate(1, sizeof(MagSample));
    busMutex = xSemaphoreCreateMutex();

    MagSample initial = {0};
    initial.status = SENSOR_STATUS_FAILED;
    xQueueOverwrite(mag_queue, &initial);

    xTaskCreate(mag_task, "mag", configMINIMAL_STACK_SIZE * 2, NULL, TASK_PRIO_SENSORS, NULL);
}

void mag_get_latest(MagSample *out) {
    xQueuePeek(mag_queue, out, 0);
}

void mag_get_counters(MagCounters *out) {
    *out = counters;
}

uint8_t mag_scan_bus(uint8_t addrs[], uint8_t reg0[], uint8_t max, bool *portOk) {
    uint32_t port = 0xFFU;
#if HELM_FEATURE_PARAMS_PERSIST
    param_get_u32(PARAM_MAG_PORT, &port);
#endif
    uint8_t n = 0;
    xSemaphoreTake(busMutex, portMAX_DELAY);
    *portOk = port < 0xFFU && bus_init((uint8_t)port);
    if (*portOk) {
        for (uint8_t addr = 0x08; addr <= 0x77 && n < max; addr++) {
            if (board_ext_i2c_probe(addr)) {
                reg0[n] = 0;
                (void)board_ext_i2c_read_regs(addr, 0x00, &reg0[n], 1);
                addrs[n++] = addr;
            }
        }
    }
    xSemaphoreGive(busMutex);
    return n;
}

#endif /* HELM_HAS_EXT_I2C */
