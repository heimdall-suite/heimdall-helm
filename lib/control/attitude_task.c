#include "attitude_task.h"

#include "board_features.h"

#if HELM_FEATURE_ATTITUDE

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "task_priorities.h"
#include "attitude.h"
#include "imu.h"
#include "params.h"
#include "supervisor.h"

/* Settings are re-read this often, so a change applies within a second
   without reading params at every sample. */
#define ATTITUDE_CONFIG_RELOAD_MS 1000U

/* Longest wait for an IMU sample (they come every 20 ms) before the task
   reports NO_IMU anyway. */
#define ATTITUDE_WAIT_MS 100U

static QueueHandle_t attitude_queue;

static void load_config(AttitudeConfig *c) {
    uint32_t v = 0;
    param_get_u32(PARAM_ATT_TAU, &v);
    c->tau_s = (float)v / 1000.0f;
    param_get_u32(PARAM_ATT_LOWPASS, &v);
    c->lowpass_hz = (float)v;
    param_get_u32(PARAM_ATT_ACCEL_FULL, &v);
    c->accel_full_g = (float)v / 1000.0f;
    param_get_u32(PARAM_ATT_ACCEL_ZERO, &v);
    c->accel_zero_g = (float)v / 1000.0f;
    param_get_u32(PARAM_ATT_TURN_FULL, &v);
    c->turn_full_dps = (float)v;
    param_get_u32(PARAM_ATT_TURN_ZERO, &v);
    c->turn_zero_dps = (float)v;
}

static void attitude_task(void *arg) {
    (void)arg;

    /* Static: this task only, and kept off its stack. */
    static AttitudeEstimate fallback;
    fallback.status = ATTITUDE_STATUS_NO_IMU;
    SupervisorHandle const handle = supervisor_register("attitude", attitude_queue, &fallback, sizeof(fallback),
                                                        pdMS_TO_TICKS(ATTITUDE_WAIT_MS * 3U));

    static Attitude filter;
    static AttitudeConfig config;
    static ImuSample imu;
    static AttitudeEstimate out;
    attitude_init(&filter);
    load_config(&config);
    TickType_t lastConfig = xTaskGetTickCount();
    TickType_t lastSample = 0;
    bool haveLast = false;

    imu_set_listener(xTaskGetCurrentTaskHandle());

    for (;;) {
        bool const woke = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ATTITUDE_WAIT_MS)) > 0U;
        TickType_t const now = xTaskGetTickCount();
        if ((TickType_t)(now - lastConfig) >= pdMS_TO_TICKS(ATTITUDE_CONFIG_RELOAD_MS)) {
            load_config(&config);
            lastConfig = now;
        }

        imu_get_latest(&imu);
        out = (AttitudeEstimate){0};
        if (!woke || imu.status != SENSOR_STATUS_OK) {
            /* Start over once samples come back: an old estimate across a
               gap would be wrong by whatever happened in it. */
            attitude_init(&filter);
            haveLast = false;
            out.status = ATTITUDE_STATUS_NO_IMU;
        } else {
            /* dt: the time the sample's mean spans, by the chip's measured
               rate (#49). A chip without a FIFO gives none: then the tick
               count, 1 ms steps on a 20 ms period. The first sample after
               a start only primes. */
            float dt = 0.0f;
            if (haveLast) {
                dt = imu.dt_s > 0.0f ? imu.dt_s : (float)(now - lastSample) * (float)portTICK_PERIOD_MS / 1000.0f;
            }
            lastSample = now;
            AttitudeResult r = {0};
            if (haveLast) {
                r = attitude_update(&filter, &config, imu.gyro_dps, imu.accel_g, dt);
            }
            haveLast = true;

            out.pitch_deg = r.pitch_deg;
            out.roll_deg = r.roll_deg;
            out.pitch_rate_dps = imu.gyro_dps[IMU_RIGHT];
            out.roll_rate_dps = imu.gyro_dps[IMU_FORWARD];
            out.trust = r.trust;
            for (int i = 0; i < 3; i++) {
                out.up[i] = filter.up[i];
            }
            if (!r.valid) {
                out.status = ATTITUDE_STATUS_CONVERGING;
            } else if (!imu.calibrated) {
                out.status = ATTITUDE_STATUS_UNCALIBRATED;
            } else {
                out.status = ATTITUDE_STATUS_OK;
            }
        }

        xQueueOverwrite(attitude_queue, &out);
        supervisor_kick(handle);
    }
}

void attitude_start(void) {
    attitude_queue = xQueueCreate(1, sizeof(AttitudeEstimate));
    AttitudeEstimate initial = {0};
    initial.status = ATTITUDE_STATUS_NO_IMU;
    xQueueOverwrite(attitude_queue, &initial);

    /* The IMU's priority: woken by each sample, it runs as soon as the IMU
       task sleeps again. Flight priority waits for #77's IMU
       prerequisites. */
    xTaskCreate(attitude_task, "attitude", configMINIMAL_STACK_SIZE, NULL, TASK_PRIO_SENSORS, NULL);
}

void attitude_get_latest(AttitudeEstimate *out) {
    xQueuePeek(attitude_queue, out, 0);
}

#endif /* HELM_FEATURE_ATTITUDE */

char const *attitude_status_name(AttitudeStatus status) {
    switch (status) {
    case ATTITUDE_STATUS_OK:
        return "OK";
    case ATTITUDE_STATUS_CONVERGING:
        return "CONVERGING";
    case ATTITUDE_STATUS_UNCALIBRATED:
        return "UNCALIBRATED";
    case ATTITUDE_STATUS_NO_IMU:
        return "NO_IMU";
    }
    return "?";
}
