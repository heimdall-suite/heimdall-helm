#include "imu.h"
#include "imu_chip.h"
#include "accel_offset.h"

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "task_priorities.h"
#include "supervisor.h"
#include "board_features.h"

#include <math.h>

#if HELM_FEATURE_PARAMS_PERSIST
#include "params.h"
#endif

/* The IMU task's stack, in minimal stacks; a board whose bus driver goes
   deeper sets its own (board_features.h). */
#ifndef HELM_IMU_STACK_MINIMALS
#define HELM_IMU_STACK_MINIMALS 1
#endif

/* Built on every board, also one without an IMU (nexus_xr). */
#ifndef HELM_IMU_CHIP_TO_BOARD
#define HELM_IMU_CHIP_TO_BOARD {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}
#endif

#define IMU_RAD_PER_DEG 0.017453293f

/* 50 Hz. The ICM42688P runs at 4 kHz, the MPU6500 at 1 kHz; with a FIFO
   (icm42688p.c) each sample is the mean of all of them since the last
   (#49). Not tuned to a control law yet (#50). */
#define IMU_TASK_PERIOD_MS 20

/* A live chip's noise changes the last bits of every sample. This many
   identical samples in a row means it has stopped (#98). */
#define IMU_FROZEN_SAMPLES 10U
/* After this many failed reads in a row, start the chip again, and then
   at the same interval until it answers. */
#define IMU_RETRY_INIT_FAILURES 25U

/* True when this sample equals the last IMU_FROZEN_SAMPLES - 1 ones. */
static bool imu_frozen(float const accel[3], float const gyro[3]) {
    static float last[6];
    static uint8_t same;
    bool equal = true;
    for (int i = 0; i < 6; i++) {
        float const v = i < 3 ? accel[i] : gyro[i - 3];
        equal = equal && v == last[i];
        last[i] = v;
    }
    same = equal ? (uint8_t)(same < IMU_FROZEN_SAMPLES ? same + 1U : same) : 0U;
    return same >= IMU_FROZEN_SAMPLES - 1U;
}

static QueueHandle_t imu_queue;

/* ---- Calibration and axes (#75) ---- */

/* Chip axis and sign for the board's forward, right and down, as mounted
   on the PCB with the board's arrow forward (board_features.h). */
static float const kChipToBoard[3][3] = HELM_IMU_CHIP_TO_BOARD;

typedef struct {
    float rotation[3][3]; /* chip axes -> boat axes */
    bool calibrated;
} ImuAxes;

static ImuAxes axes;
static float bias[3];      /* in use, chip axes */
static float savedBias[3]; /* from the params */
static bool biasMeasured;
/* Accelerometer offset (#173), chip axes, taken off every sample before
   anything else sees it. Z stays 0. */
static float accelOffset[3];
static int32_t accelOffsetMg[2];

static void multiply(float const a[3][3], float const b[3][3], float out[3][3]) {
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            out[r][c] = a[r][0] * b[0][c] + a[r][1] * b[1][c] + a[r][2] * b[2][c];
        }
    }
}

/* Uses sinf/cosf, so it runs in main() or the CLI task, not on the IMU
   task's small stack. `mount` is the board's arrow, clockwise from the bow
   seen from above. */
static void build_axes(uint32_t mount, float pitchDeg, float rollDeg, bool calibrated) {
    static float const kQuarterCos[4] = {1.0f, 0.0f, -1.0f, 0.0f};
    static float const kQuarterSin[4] = {0.0f, 1.0f, 0.0f, -1.0f};
    float const cm = kQuarterCos[mount & 3U];
    float const sm = kQuarterSin[mount & 3U];
    float const cp = cosf(pitchDeg * IMU_RAD_PER_DEG);
    float const sp = sinf(pitchDeg * IMU_RAD_PER_DEG);
    float const cr = cosf(rollDeg * IMU_RAD_PER_DEG);
    float const sr = sinf(rollDeg * IMU_RAD_PER_DEG);

    /* Turns a board lying at (pitch, roll) back to level... */
    float const level[3][3] = {{cp, sp * sr, sp * cr}, {0.0f, cr, -sr}, {-sp, cp * sr, cp * cr}};
    /* ...then from the board's arrow to the bow. */
    float const yaw[3][3] = {{cm, -sm, 0.0f}, {sm, cm, 0.0f}, {0.0f, 0.0f, 1.0f}};

    float boardToBoat[3][3];
    ImuAxes next;
    multiply(yaw, level, boardToBoat);
    multiply(boardToBoat, kChipToBoard, next.rotation);
    next.calibrated = calibrated;

    taskENTER_CRITICAL();
    axes = next;
    taskEXIT_CRITICAL();
}

static float param_float(int id, float scale) {
#if HELM_FEATURE_PARAMS_PERSIST
    uint32_t value = 0;
    param_get_u32((ParamId)id, &value);
    return (float)(int32_t)value * scale;
#else
    (void)id;
    (void)scale;
    return 0.0f;
#endif
}

static void load_calibration(void) {
#if HELM_FEATURE_PARAMS_PERSIST
    uint32_t mount = 0;
    uint32_t calibrated = 0;
    param_get_u32(PARAM_IMU_MOUNT, &mount);
    param_get_u32(PARAM_IMU_CALIBRATED, &calibrated);
    for (int i = 0; i < 3; i++) {
        savedBias[i] = bias[i] = param_float(PARAM_IMU_GYRO_X + i, 0.001f);
    }
    for (int i = 0; i < 2; i++) {
        uint32_t mg = 0;
        param_get_u32((ParamId)(PARAM_IMU_ACC_X + i), &mg);
        accelOffsetMg[i] = (int32_t)mg;
    }
    taskENTER_CRITICAL();
    accelOffset[0] = (float)accelOffsetMg[0] * 0.001f;
    accelOffset[1] = (float)accelOffsetMg[1] * 0.001f;
    taskEXIT_CRITICAL();
    build_axes(mount, param_float(PARAM_IMU_LEVEL_PITCH, 0.01f), param_float(PARAM_IMU_LEVEL_ROLL, 0.01f),
               calibrated != 0U);
#else
    build_axes(0U, 0.0f, 0.0f, false);
#endif
}

/* A run of consecutive samples, chip axes: gyro, then accel. Sums are
   relative to the first sample, so the squares keep their precision. */
typedef struct {
    uint16_t n;
    float first[6];
    float sum[6];
    float sumSq[6];
} ImuWindow;

static ImuWindow window;

#define BOOT_WINDOW_SAMPLES 50U        /* 1 s */
#define CALIBRATE_WINDOW_SAMPLES 100U  /* 2 s */
#define BOOT_SKIP_SAMPLES 25U          /* chip settling */
#define STILL_GYRO_SD_DPS 0.5f         /* h743 lying still: 0.04-0.09 */
#define STILL_ACCEL_SD_G 0.05f         /* h743 lying still: 0.002 */
#define MAX_BIAS_DPS 20.0f
/* A slow, steady turn looks still. Further than this from the saved bias
   and it's the boat turning, not the gyro drifting. */
#define MAX_BIAS_CHANGE_DPS 5.0f

static void window_add(float const gyro[3], float const accel[3]) {
    for (int i = 0; i < 6; i++) {
        float const v = i < 3 ? gyro[i] : accel[i - 3];
        if (window.n == 0U) {
            window.first[i] = v;
            window.sum[i] = 0.0f;
            window.sumSq[i] = 0.0f;
        }
        float const d = v - window.first[i];
        window.sum[i] += d;
        window.sumSq[i] += d * d;
    }
    window.n++;
}

static float window_mean(int i) {
    return window.first[i] + window.sum[i] / (float)window.n;
}

static bool window_still(void) {
    for (int i = 0; i < 6; i++) {
        float const m = window.sum[i] / (float)window.n;
        float const limit = i < 3 ? STILL_GYRO_SD_DPS : STILL_ACCEL_SD_G;
        if (window.sumSq[i] / (float)window.n - m * m > limit * limit) {
            return false;
        }
    }
    return true;
}

/* imu_calibrate() asks, the IMU task measures. The window is left in place
   for the caller, who reads it while the state is DONE. */
typedef enum { CAL_IDLE, CAL_REQUESTED, CAL_RUNNING, CAL_DONE, CAL_FAILED } CalState;
static volatile CalState calState;

static void boot_bias_step(void) {
    if (window.n < BOOT_WINDOW_SAMPLES) {
        return;
    }
    bool ok = window_still();
    for (int i = 0; i < 3 && ok; i++) {
        float const m = window_mean(i);
        float const reference = axes.calibrated ? savedBias[i] : 0.0f;
        float const limit = axes.calibrated ? MAX_BIAS_CHANGE_DPS : MAX_BIAS_DPS;
        ok = (m - reference) < limit && (m - reference) > -limit;
    }
    if (ok) {
        for (int i = 0; i < 3; i++) {
            bias[i] = window_mean(i);
        }
        biasMeasured = true;
    }
    window.n = 0U; /* moved: try again */
}

static void calibration_step(bool readOk, float const gyro[3], float const accel[3]) {
    static uint16_t skipped;

    switch (calState) {
    case CAL_REQUESTED:
        window.n = 0U;
        calState = CAL_RUNNING;
        /* fall through */
    case CAL_RUNNING:
        if (!readOk) {
            calState = CAL_FAILED;
            return;
        }
        window_add(gyro, accel);
        if (window.n >= CALIBRATE_WINDOW_SAMPLES) {
            calState = CAL_DONE;
        }
        return;
    case CAL_DONE:
    case CAL_FAILED:
        return; /* the caller has the window */
    case CAL_IDLE:
        break;
    }

    if (biasMeasured) {
        return;
    }
    if (!readOk) {
        window.n = 0U;
        return;
    }
    if (skipped < BOOT_SKIP_SAMPLES) {
        skipped++;
        return;
    }
    window_add(gyro, accel);
    boot_bias_step();
}

#if HELM_FEATURE_PARAMS_PERSIST
static uint32_t rounded(float v) {
    return (uint32_t)(int32_t)(v < 0.0f ? v - 0.5f : v + 0.5f);
}

static ImuCalibrateResult calibrate_from_window(void) {
    if (!window_still()) {
        return IMU_CALIBRATE_MOVING;
    }

    float g[3]; /* specific force, board axes */
    for (int r = 0; r < 3; r++) {
        g[r] = 0.0f;
        for (int c = 0; c < 3; c++) {
            g[r] += kChipToBoard[r][c] * window_mean(3 + c);
        }
    }
    float const magnitude = sqrtf(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
    if (magnitude < 0.8f || magnitude > 1.2f) {
        return IMU_CALIBRATE_BAD_READING;
    }
    if (-g[IMU_DOWN] < 0.866f * magnitude) {
        return IMU_CALIBRATE_TILTED;
    }

    /* Whole params-sized units, so what's applied now is exactly what's
       loaded after a reboot. */
    uint32_t values[6];
    for (int i = 0; i < 3; i++) {
        float const m = window_mean(i);
        if (m > MAX_BIAS_DPS || m < -MAX_BIAS_DPS) {
            return IMU_CALIBRATE_BAD_READING;
        }
        values[i] = rounded(m * 1000.0f);
    }
    float const pitch = atan2f(g[IMU_FORWARD], sqrtf(g[IMU_RIGHT] * g[IMU_RIGHT] + g[IMU_DOWN] * g[IMU_DOWN]));
    float const roll = atan2f(-g[IMU_RIGHT], -g[IMU_DOWN]);
    values[3] = rounded(pitch / IMU_RAD_PER_DEG * 100.0f);
    values[4] = rounded(roll / IMU_RAD_PER_DEG * 100.0f);
    values[5] = 1U;
    if (!param_set_range(PARAM_IMU_GYRO_X, values, 6U)) {
        return IMU_CALIBRATE_NOT_SAVED;
    }
    load_calibration();
    biasMeasured = true;
    return IMU_CALIBRATE_OK;
}

/* Has the IMU task fill the window (about 2 s) and waits for it. True if
   it's full; then the caller reads it and calls window_release(). */
static bool window_measure(void) {
    if (calState != CAL_IDLE) {
        return false;
    }
    calState = CAL_REQUESTED;
    for (uint32_t waited = 0; waited < 3000U; waited += 50U) {
        vTaskDelay(pdMS_TO_TICKS(50));
        if (calState == CAL_DONE || calState == CAL_FAILED) {
            break;
        }
    }
    return calState == CAL_DONE;
}

static void window_release(void) {
    window.n = 0U;
    calState = CAL_IDLE;
}

ImuCalibrateResult imu_calibrate(void) {
    if (calState != CAL_IDLE) {
        return IMU_CALIBRATE_NO_DATA;
    }
    ImuCalibrateResult const result = window_measure() ? calibrate_from_window() : IMU_CALIBRATE_NO_DATA;
    window_release();
    return result;
}

/* `imu accel` (#173). Between the steps the IMU task adds up the gyro's
   turn about the chip's Z, so the second step knows the board was
   turned. */
static float accelFirst[3];
static bool accelHaveFirst;
static volatile bool turnCounting;
static volatile float turnDeg;

ImuCalibrateResult imu_accel_step(uint8_t step, ImuAccelReport *report) {
    if (step != 1U && step != 2U) {
        return IMU_CALIBRATE_NO_DATA;
    }
    if (step == 2U && !accelHaveFirst) {
        return IMU_CALIBRATE_NO_FIRST_STEP;
    }
    if (calState != CAL_IDLE) {
        return IMU_CALIBRATE_NO_DATA;
    }
    ImuCalibrateResult result = IMU_CALIBRATE_OK;
    float mean[3] = {0.0f, 0.0f, 0.0f};
    if (!window_measure()) {
        result = IMU_CALIBRATE_NO_DATA;
    } else if (!window_still()) {
        result = IMU_CALIBRATE_MOVING;
    } else {
        for (int i = 0; i < 3; i++) {
            mean[i] = window_mean(3 + i);
        }
    }
    window_release();
    if (result != IMU_CALIBRATE_OK) {
        return result;
    }

    if (step == 1U) {
        for (int i = 0; i < 3; i++) {
            accelFirst[i] = mean[i];
        }
        accelHaveFirst = true;
        turnDeg = 0.0f;
        turnCounting = true;
        return IMU_CALIBRATE_OK;
    }

    turnCounting = false;
    accelHaveFirst = false;
    report->turnedDeg = turnDeg;
    switch (accel_offset_compute(accelFirst, mean, turnDeg, accelOffsetMg, report->offsetMg)) {
    case ACCEL_OFFSET_OK:
        break;
    case ACCEL_OFFSET_NOT_FLAT:
        return IMU_CALIBRATE_TILTED;
    case ACCEL_OFFSET_NOT_TURNED:
        return IMU_CALIBRATE_NOT_TURNED;
    case ACCEL_OFFSET_TOO_LARGE:
        return IMU_CALIBRATE_BAD_READING;
    }

    /* The level was measured with the old offset: it no longer holds, so
       the board reads as uncalibrated until `imu calibrate` runs again. */
    uint32_t const values[2] = {(uint32_t)report->offsetMg[0], (uint32_t)report->offsetMg[1]};
    if (!param_set_range(PARAM_IMU_ACC_X, values, 2U) || !param_set_u32(PARAM_IMU_CALIBRATED, 0U)) {
        return IMU_CALIBRATE_NOT_SAVED;
    }
    load_calibration();
    return IMU_CALIBRATE_OK;
}
#else
ImuCalibrateResult imu_calibrate(void) {
    return IMU_CALIBRATE_NOT_SAVED;
}

ImuCalibrateResult imu_accel_step(uint8_t step, ImuAccelReport *report) {
    (void)step;
    (void)report;
    return IMU_CALIBRATE_NOT_SAVED;
}
#endif

char const *imu_calibrate_result_name(ImuCalibrateResult result) {
    switch (result) {
    case IMU_CALIBRATE_OK:
        return "ok (set, not saved yet: param save)";
    case IMU_CALIBRATE_MOVING:
        return "REJECTED -- moving";
    case IMU_CALIBRATE_TILTED:
        return "REJECTED -- more than 30 degrees from upright";
    case IMU_CALIBRATE_NO_DATA:
        return "FAILED -- no IMU data";
    case IMU_CALIBRATE_BAD_READING:
        return "FAILED -- implausible reading";
    case IMU_CALIBRATE_NOT_SAVED:
        return "FAILED -- a save is running, try again";
    case IMU_CALIBRATE_NO_FIRST_STEP:
        return "REJECTED -- run `imu accel 1` first";
    case IMU_CALIBRATE_NOT_TURNED:
        return "REJECTED -- not turned 180 degrees (150-210) since `imu accel 1`";
    }
    return "FAILED";
}

bool imu_bias_measured(void) {
    return biasMeasured;
}

void imu_get_bias(float bias_dps[3]) {
    for (int i = 0; i < 3; i++) {
        bias_dps[i] = bias[i];
    }
}

void imu_get_accel_offset_mg(int32_t offset_mg[2]) {
    offset_mg[0] = accelOffsetMg[0];
    offset_mg[1] = accelOffsetMg[1];
}

/* ---- The chip's real rate (#49) ----

   The chip's rate comes from its own oscillator, which can be a percent
   or so off: as a gyro scale error, a percent of every turn. Counted
   against the board's crystal over 10 s, the rate is good to 0.02 %. */
#define RATE_WINDOW_MS 10000U

static float volatile measuredRate;

float imu_measured_rate_hz(void) {
    return measuredRate;
}

/* Called after every read; samples = 0 after a failed one. */
static void rate_step(uint16_t samples, TickType_t now) {
    static uint32_t counted;
    static TickType_t start;
    static bool running;
    if (samples == 0U) {
        running = false; /* lost samples: start over */
        return;
    }
    if (!running) {
        /* This read's samples are from before now: count from the next. */
        running = true;
        counted = 0U;
        start = now;
        return;
    }
    counted += samples;
    uint32_t const ms = (uint32_t)(now - start) * portTICK_PERIOD_MS;
    if (ms >= RATE_WINDOW_MS) {
        measuredRate = (float)counted * 1000.0f / (float)ms;
        counted = 0U;
        start = now;
    }
}

/* Notified after every sample (imu_set_listener()). */
static TaskHandle_t volatile listener;

/* Given every good read's raw samples (imu_set_raw_listener()). */
static ImuRawListener volatile rawListener;
static uint32_t sampleNumber; /* every chip sample since boot */

static void imu_task(void *arg) {
    (void)arg;

    /* Registers from its own task, as every module does. */
    /* Static here and below: afroflight32's task has 384 bytes of stack,
       and the I2C read alone needs about 200 of them. */
    static ImuSample fallback;
    fallback.status = SENSOR_STATUS_FAILED;
    SupervisorHandle handle = supervisor_register("imu", imu_queue, &fallback, sizeof(fallback),
                                                   pdMS_TO_TICKS(IMU_TASK_PERIOD_MS * 3));

    /* Start the chip (imu_chip.h); again below while reads keep failing
       (#98). */
    static bool chipReady;
    static uint8_t failures;
    chipReady = imu_chip_init();

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(IMU_TASK_PERIOD_MS));

        static ImuSample sample;
        static float accel[3];
        static float gyro[3];
        static float temp;
        static uint16_t samples;
        sample = (ImuSample){0};
        samples = 0U;
        bool readOk = chipReady && imu_chip_read(accel, gyro, &temp, &samples);
        readOk = readOk && !imu_frozen(accel, gyro);
        static TickType_t lastRead;
        TickType_t const now = xTaskGetTickCount();
        if (readOk) {
            for (int i = 0; i < 3; i++) {
                accel[i] -= accelOffset[i];
            }
            /* By the time between reads, not dt_s: a chip read one sample
               at a time has none. */
            if (turnCounting) {
                turnDeg += (gyro[2] - bias[2]) * (float)((now - lastRead) * portTICK_PERIOD_MS) * 0.001f;
            }
        }
        lastRead = now;
        if (readOk) {
            failures = 0U;
        } else if (++failures >= IMU_RETRY_INIT_FAILURES) {
            failures = 0U;
            chipReady = imu_chip_init();
        }
        calibration_step(readOk, gyro, accel);
        rate_step(readOk ? samples : 0U, now);
        if (readOk && samples > 0U) {
            float const rate = measuredRate > 0.0f ? measuredRate : imu_chip_rate_hz();
            sample.dt_s = (float)samples / rate;
            ImuRawListener const tap = rawListener;
            if (tap != NULL) {
                uint16_t count = 0U;
                bool overflowed = false;
                int16_t const (*raw)[6] = imu_chip_raw(&count, &overflowed);
                if (count > 0U) {
                    tap(sampleNumber, raw, count, overflowed);
                }
            }
            sampleNumber += samples;
        }
        if (readOk) {
            for (int r = 0; r < 3; r++) {
                for (int c = 0; c < 3; c++) {
                    sample.accel_g[r] += axes.rotation[r][c] * accel[c];
                    sample.gyro_dps[r] += axes.rotation[r][c] * (gyro[c] - bias[c]);
                }
            }
            sample.calibrated = axes.calibrated;
            sample.temperature_c = temp;
            sample.status = SENSOR_STATUS_OK;
        } else {
            /* Never an old or zeroed sample marked OK. */
            sample.status = SENSOR_STATUS_FAILED;
        }

        xQueueOverwrite(imu_queue, &sample);
        if (listener != NULL) {
            xTaskNotifyGive(listener);
        }
        supervisor_kick(handle);
    }
}

void imu_set_listener(TaskHandle_t task) {
    listener = task;
}

void imu_set_raw_listener(ImuRawListener l) {
    rawListener = l;
}

void imu_raw_scale(float *accel_g_per_lsb, float *gyro_dps_per_lsb) {
    imu_chip_scale(accel_g_per_lsb, gyro_dps_per_lsb);
}

float imu_rate_hz(void) {
    return imu_chip_rate_hz();
}

uint32_t imu_config_lost(uint8_t seen[2]) {
    return imu_chip_config_lost(seen);
}

void imu_get_rotation(float rotation[3][3], bool *calibrated) {
    taskENTER_CRITICAL();
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            rotation[r][c] = axes.rotation[r][c];
        }
    }
    *calibrated = axes.calibrated;
    taskEXIT_CRITICAL();
}

void imu_start(void) {
    load_calibration();
    imu_queue = xQueueCreate(1, sizeof(ImuSample));

    /* Seed the queue before anything reads it. */
    ImuSample initial = {0};
    initial.status = SENSOR_STATUS_FAILED;
    xQueueOverwrite(imu_queue, &initial);

    xTaskCreate(imu_task, "imu", configMINIMAL_STACK_SIZE * HELM_IMU_STACK_MINIMALS, NULL, TASK_PRIO_SENSORS, NULL);
}

void imu_get_latest(ImuSample *out) {
    xQueuePeek(imu_queue, out, 0);
}
