#include "mag.h"

#include "board_features.h"

/* Empty on a board without an external I2C bus (board_ext_i2c_*()). */
#if HELM_HAS_EXT_I2C

#include <math.h>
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
   starts the next. Plenty for a heading. */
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

/* ---- Calibration and axes (#177) ---- */

/* The IST8310's axes, as ist8310_read() gives them, against the
   module's arrow: forward, right, down. Holybro's M9N, on the bench
   (#177): flat and label up, Z read +37 uT (down, 56 N); pointed N, E,
   S and W, the field went round with forward = +Y and right = +X. A
   mirror image (+Y, +X, +Z isn't right-handed), which this matrix takes
   care of. */
static float const kChipToModule[3][3] = {{0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}};

/* Settings are re-read this often, so a change applies within a second. */
#define MAG_CONFIG_RELOAD_MS 1000U

typedef struct {
    float offset[3];      /* uT, chip axes */
    float soft[3][3];     /* chip axes, symmetric */
    float rotation[3][3]; /* chip -> boat */
    bool calibrated;
} Axes;

/* Only the mag task reads or writes this. */
static Axes axes;

/* Set by mag_calibrate_finish() (CLI task): reload before the next sample. */
static volatile bool reloadNow;

/* From the params: the mag task's copy, or a finish's own (CLI or radio
   task), so neither touches the other's. */
static void read_axes(Axes *out) {
    uint32_t mount = 0U;
    uint32_t calibrated = 0U;
    /* soft.xy, .xz, .yz: the matrix's upper half, mirrored. */
    static uint8_t const kCrossRow[3] = {0U, 0U, 1U};
    static uint8_t const kCrossCol[3] = {1U, 2U, 2U};
    for (int i = 0; i < 3; i++) {
        uint32_t off = 0U;
        uint32_t scale = 1000U;
        uint32_t cross = 0U;
#if HELM_FEATURE_PARAMS_PERSIST
        param_get_u32((ParamId)(PARAM_MAG_OFF_X + i), &off);
        param_get_u32((ParamId)(PARAM_MAG_SCALE_X + i), &scale);
        param_get_u32((ParamId)(PARAM_MAG_SOFT_XY + i), &cross);
#endif
        out->offset[i] = (float)(int32_t)off * 0.001f;
        out->soft[i][i] = (float)scale * 0.001f;
        out->soft[kCrossRow[i]][kCrossCol[i]] = (float)(int32_t)cross * 0.001f;
        out->soft[kCrossCol[i]][kCrossRow[i]] = (float)(int32_t)cross * 0.001f;
    }
#if HELM_FEATURE_PARAMS_PERSIST
    param_get_u32(PARAM_MAG_MOUNT, &mount);
    param_get_u32(PARAM_MAG_CALIBRATED, &calibrated);
#endif
    out->calibrated = calibrated != 0U;

    /* A quarter turn about down: the module's arrow to the bow. */
    static float const kCos[4] = {1.0f, 0.0f, -1.0f, 0.0f};
    static float const kSin[4] = {0.0f, 1.0f, 0.0f, -1.0f};
    float const c = kCos[mount & 3U];
    float const s = kSin[mount & 3U];
    float const yaw[3][3] = {{c, -s, 0.0f}, {s, c, 0.0f}, {0.0f, 0.0f, 1.0f}};
    for (int r = 0; r < 3; r++) {
        for (int k = 0; k < 3; k++) {
            float sum = 0.0f;
            for (int j = 0; j < 3; j++) {
                sum += yaw[r][j] * kChipToModule[j][k];
            }
            out->rotation[r][k] = sum;
        }
    }
}

/* One raw sample (chip axes, uT), corrected, in boat axes. */
static void to_boat(Axes const *a, float const raw[3], float boat[3]) {
    float d[3];
    float corrected[3];
    for (int i = 0; i < 3; i++) {
        d[i] = raw[i] - a->offset[i];
    }
    for (int r = 0; r < 3; r++) {
        corrected[r] = a->soft[r][0] * d[0] + a->soft[r][1] * d[1] + a->soft[r][2] * d[2];
    }
    for (int r = 0; r < 3; r++) {
        boat[r] = a->rotation[r][0] * corrected[0] + a->rotation[r][1] * corrected[1] + a->rotation[r][2] * corrected[2];
    }
}

/* Collecting: the mag task adds, the CLI or radio task starts and
   finishes. Under calMutex, both sides: not a critical section, as the
   fit's refit is software double math (the F7 has a single-precision
   FPU), too long with interrupts off. One at a time: the calibration
   (mag_calibrate_*()) or the flat turn (mag_level_turn_*()). */
static SemaphoreHandle_t calMutex;
static MagCal cal;
static MagLevel level;
static bool calStarted;
static bool calRunning;
static bool levelStarted;
static bool levelRunning;
static TickType_t calSince;

static bool timed_out(void) {
    return (TickType_t)(xTaskGetTickCount() - calSince) >= pdMS_TO_TICKS(MAG_CALIBRATE_MAX_MS);
}

/* The mag task, every fresh sample; boat: it corrected, or NULL while
   not calibrated. */
static void collect(float const raw[3], float const *boat) {
    xSemaphoreTake(calMutex, portMAX_DELAY);
    if (calRunning || levelRunning) {
        if (timed_out()) {
            calRunning = false;
            levelRunning = false;
        } else if (calRunning) {
            mag_cal_add(&cal, raw);
        } else if (boat != NULL) {
            mag_level_add(&level, boat);
        }
    }
    xSemaphoreGive(calMutex);
}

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

    read_axes(&axes);
    TickType_t lastConfig = xTaskGetTickCount();

    MagSample sample = fallback;
    uint8_t addr = 0;
    uint8_t misses = 0;
    TickType_t lastSearch = xTaskGetTickCount() - pdMS_TO_TICKS(MAG_SEARCH_PERIOD_MS);

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(MAG_TASK_PERIOD_MS));

        if (reloadNow || (TickType_t)(xTaskGetTickCount() - lastConfig) >= pdMS_TO_TICKS(MAG_CONFIG_RELOAD_MS)) {
            reloadNow = false;
            read_axes(&axes);
            lastConfig = xTaskGetTickCount();
        }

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
                float boat[3];
                to_boat(&axes, field, boat);
                collect(field, axes.calibrated ? boat : NULL);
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

        sample.calibrated = axes.calibrated;
        sample.heading_valid = false;
        if (sample.status != SENSOR_STATUS_FAILED && axes.calibrated) {
            float boat[3];
            to_boat(&axes, sample.field_ut, boat);
            sample.heading_valid = mag_heading_deg(boat, &sample.heading_deg);
        }
        if (!sample.heading_valid) {
            sample.heading_deg = 0.0f;
        }

        xQueueOverwrite(mag_queue, &sample);
        supervisor_kick(handle);
    }
}

void mag_start(void) {
    mag_queue = xQueueCreate(1, sizeof(MagSample));
    busMutex = xSemaphoreCreateMutex();
    calMutex = xSemaphoreCreateMutex();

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

void mag_calibrate_start(void) {
    xSemaphoreTake(calMutex, portMAX_DELAY);
    mag_cal_start(&cal);
    calSince = xTaskGetTickCount();
    calStarted = true;
    calRunning = true;
    levelStarted = false;
    levelRunning = false;
    xSemaphoreGive(calMutex);
}

void mag_calibrate_cancel(void) {
    xSemaphoreTake(calMutex, portMAX_DELAY);
    calStarted = false;
    calRunning = false;
    xSemaphoreGive(calMutex);
}

/* The fit runs under calMutex too: mag_cal.c isn't reentrant. */
void mag_calibrate_progress(MagCalProgress *out) {
    xSemaphoreTake(calMutex, portMAX_DELAY);
    out->started = calStarted;
    out->running = calRunning;
    out->samples = cal.samples;
    out->rejected = cal.rejected;
    mag_cal_status(&cal, &out->status);
    for (int i = 0; i < 3; i++) {
        out->span_ut[i] = cal.samples > 0U ? cal.max[i] - cal.min[i] : 0.0f;
    }
    xSemaphoreGive(calMutex);
}

MagCalResult mag_calibrate_finish(float offset_ut[3], float soft[3][3]) {
    xSemaphoreTake(calMutex, portMAX_DELAY);
    calStarted = false;
    calRunning = false;
    MagCalResult const r = mag_cal_finish(&cal, offset_ut, soft);
    xSemaphoreGive(calMutex);
    if (r != MAG_CAL_OK) {
        return r;
    }
#if HELM_FEATURE_PARAMS_PERSIST
    /* mag.off.x .. mag.calibrated, in one go: offset, the diagonal,
       xy xz yz, the flag. */
    uint32_t values[10];
    for (int i = 0; i < 3; i++) {
        values[i] = (uint32_t)(int32_t)lroundf(offset_ut[i] * 1000.0f);
        values[3 + i] = (uint32_t)lroundf(soft[i][i] * 1000.0f);
    }
    values[6] = (uint32_t)(int32_t)lroundf(soft[0][1] * 1000.0f);
    values[7] = (uint32_t)(int32_t)lroundf(soft[0][2] * 1000.0f);
    values[8] = (uint32_t)(int32_t)lroundf(soft[1][2] * 1000.0f);
    values[9] = 1U;
    if (!param_set_range(PARAM_MAG_OFF_X, values, 10U)) {
        return MAG_CAL_BUSY;
    }
#endif
    reloadNow = true;
    return r;
}

bool mag_level_turn_start(void) {
#if HELM_FEATURE_PARAMS_PERSIST
    uint32_t calibrated = 0U;
    param_get_u32(PARAM_MAG_CALIBRATED, &calibrated);
    if (calibrated == 0U) {
        return false;
    }
#endif
    xSemaphoreTake(calMutex, portMAX_DELAY);
    mag_level_start(&level);
    calSince = xTaskGetTickCount();
    levelStarted = true;
    levelRunning = true;
    calStarted = false;
    calRunning = false;
    xSemaphoreGive(calMutex);
    return true;
}

void mag_level_turn_cancel(void) {
    xSemaphoreTake(calMutex, portMAX_DELAY);
    levelStarted = false;
    levelRunning = false;
    xSemaphoreGive(calMutex);
}

void mag_level_turn_progress(MagLevelProgress *out) {
    xSemaphoreTake(calMutex, portMAX_DELAY);
    out->started = levelStarted;
    out->running = levelRunning;
    out->samples = level.samples;
    mag_level_status(&level, &out->status);
    xSemaphoreGive(calMutex);
}

/* Under calMutex. */
static MagCalResult level_turn_apply(float shift_ut[3]) {
    float centre[2];
    MagCalResult const r = mag_level_finish(&level, centre);
    if (r != MAG_CAL_OK) {
        return r;
    }
    /* boat = R soft (raw - off). Taking (cx, cy, 0) off boat means
       soft (off' - off) = R' (cx, cy, 0): R is a rotation. */
    static Axes now; /* off the caller's stack */
    read_axes(&now);
    float const c3[3] = {centre[0], centre[1], 0.0f};
    float inCorrected[3];
    for (int k = 0; k < 3; k++) {
        inCorrected[k] = now.rotation[0][k] * c3[0] + now.rotation[1][k] * c3[1] + now.rotation[2][k] * c3[2];
    }
    if (!mag_cal_solve3(now.soft, inCorrected, shift_ut)) {
        return MAG_CAL_POOR_FIT;
    }
#if HELM_FEATURE_PARAMS_PERSIST
    uint32_t values[3];
    for (int i = 0; i < 3; i++) {
        values[i] = (uint32_t)(int32_t)lroundf((now.offset[i] + shift_ut[i]) * 1000.0f);
    }
    if (!param_set_range(PARAM_MAG_OFF_X, values, 3U)) {
        return MAG_CAL_BUSY;
    }
#endif
    reloadNow = true;
    return r;
}

/* Each turn counts once: the shift is added to the offset, so finishing
   the same turn again (a double tap on the radio) would add it twice.
   Busy set nothing, so then the turn stays, to be finished again. */
MagCalResult mag_level_turn_finish(float shift_ut[3]) {
    MagCalResult r = MAG_CAL_TOO_FEW; /* no turn started: no samples */
    xSemaphoreTake(calMutex, portMAX_DELAY);
    if (levelStarted) {
        r = level_turn_apply(shift_ut);
        levelRunning = false;
        levelStarted = r == MAG_CAL_BUSY;
    }
    xSemaphoreGive(calMutex);
    return r;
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
