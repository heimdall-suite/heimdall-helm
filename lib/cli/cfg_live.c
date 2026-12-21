#include "board_features.h"

#if HELM_FEATURE_CLI && HELM_FEATURE_PARAMS_PERSIST

#include "cfg_live.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "board_hal.h"
#include "cfg_stream.h"
#include "mapping.h"
#include "rx.h"
#include "servo.h"
#include "shell.h"
#if HELM_FEATURE_TELEMETRY
#include "telemetry.h"
#endif
#if HELM_HAS_IMU
#include "imu.h"
#endif
#if HELM_HAS_BARO
#include "baro.h"
#endif
#if HELM_HAS_CPU_TEMP
#include "board.h"
#endif
#if HELM_HAS_EXT_I2C
#include <math.h>
#include "mag.h"
#endif

/* ---- the catalogue: what `cfg fields` lists and a telem line carries ----
   The client lays out whatever is listed here (group, unit, decimals), so
   a new value is one row, no configurator release. Names are the client's
   translation keys: rename one only together with the configurator. */

typedef enum {
    SRC_TELEMETRY, /* a TelemetryField, null unless OK */
    SRC_BARO_PRESSURE,
    SRC_TEMP_CPU,
    SRC_TEMP_IMU,
    SRC_TEMP_BARO,
    SRC_PITCH_MODE,
    SRC_UPTIME,
    SRC_MAG, /* telemField: the chip axis 0-2, or 3 for the total */
} FieldSource;

typedef struct {
    char const *name;
    char const *group;
    char const *kind;    /* NULL = number; "enum", "date" (yymmdd), "time" (hhmmss UTC) */
    char const *unit;    /* NULL = none */
    uint8_t dp;          /* decimals sent */
    uint8_t source;      /* FieldSource */
    uint8_t telemField;  /* SRC_TELEMETRY only */
    char const *choices; /* enum: as in params.c, "0=OFF,1=LIMIT" */
} LiveField;

static LiveField const kFields[] = {
#if HELM_FEATURE_TELEMETRY && HELM_HAS_BATTERY_SENSE
    {"batt.v", "battery", NULL, "V", 2, SRC_TELEMETRY, TELEM_FIELD_BATTERY_VOLTAGE, NULL},
    {"batt.a", "battery", NULL, "A", 1, SRC_TELEMETRY, TELEM_FIELD_BATTERY_CURRENT, NULL},
#endif
#if HELM_FEATURE_TELEMETRY && HELM_HAS_GPS_UART_TRANSPORT
    {"gps.lat", "gps", NULL, "deg", 6, SRC_TELEMETRY, TELEM_FIELD_GPS_LATITUDE, NULL},
    {"gps.lon", "gps", NULL, "deg", 6, SRC_TELEMETRY, TELEM_FIELD_GPS_LONGITUDE, NULL},
    {"gps.alt", "gps", NULL, "m", 1, SRC_TELEMETRY, TELEM_FIELD_GPS_ALTITUDE, NULL},
    {"gps.spd", "gps", NULL, "m/s", 1, SRC_TELEMETRY, TELEM_FIELD_GPS_SPEED, NULL},
    {"gps.sats", "gps", NULL, NULL, 0, SRC_TELEMETRY, TELEM_FIELD_GPS_SATELLITES, NULL},
    {"gps.date", "gps", "date", NULL, 0, SRC_TELEMETRY, TELEM_FIELD_GPS_DATE, NULL},
    {"gps.time", "gps", "time", NULL, 0, SRC_TELEMETRY, TELEM_FIELD_GPS_TIME, NULL},
#endif
#if HELM_HAS_BARO
    {"baro.p", "baro", NULL, "Pa", 0, SRC_BARO_PRESSURE, 0, NULL},
#endif
#if HELM_HAS_CPU_TEMP
    {"temp.cpu", "temp", NULL, "degC", 1, SRC_TEMP_CPU, 0, NULL},
#endif
#if HELM_HAS_IMU
    {"temp.imu", "temp", NULL, "degC", 1, SRC_TEMP_IMU, 0, NULL},
#endif
#if HELM_HAS_BARO
    {"temp.baro", "temp", NULL, "degC", 1, SRC_TEMP_BARO, 0, NULL},
#endif
#if HELM_HAS_EXT_I2C
    /* The external compass (#57), raw: the chip's axes, no calibration
       or heading yet (#177). Null while no compass is found. */
    {"mag.x", "mag", NULL, "uT", 1, SRC_MAG, 0, NULL},
    {"mag.y", "mag", NULL, "uT", 1, SRC_MAG, 1, NULL},
    {"mag.z", "mag", NULL, "uT", 1, SRC_MAG, 2, NULL},
    {"mag.total", "mag", NULL, "uT", 1, SRC_MAG, 3, NULL},
#endif
    /* PitchMode (mapping.h): what the firmware decided, failsafe included. */
    {"pitch.mode", "pitch", "enum", NULL, 0, SRC_PITCH_MODE, 0, "0=OFF,1=LIMIT,2=ACTIVE"},
#if HELM_FEATURE_TELEMETRY && HELM_FEATURE_ATTITUDE
    /* The attitude estimator (#49): bow up and right side down positive,
       null until it has settled. */
    {"att.pitch", "attitude", NULL, "deg", 1, SRC_TELEMETRY, TELEM_FIELD_ATTITUDE_PITCH, NULL},
    {"att.roll", "attitude", NULL, "deg", 1, SRC_TELEMETRY, TELEM_FIELD_ATTITUDE_ROLL, NULL},
#endif
#if HELM_FEATURE_TELEMETRY && HELM_FEATURE_BLACKBOX && HELM_HAS_SPI_NAND
    /* The blackbox (#43): TelemetryLogState, and the flash in use. */
    {"log.state", "log", "enum", NULL, 0, SRC_TELEMETRY, TELEM_FIELD_LOG_STATE, "0=off,1=recording,2=fault"},
    {"log.flash", "log", NULL, "%", 0, SRC_TELEMETRY, TELEM_FIELD_LOG_FLASH_USED, NULL},
#endif
    {"sys.up", "sys", NULL, "s", 0, SRC_UPTIME, 0, NULL},
#if HELM_FEATURE_TELEMETRY && configGENERATE_RUN_TIME_STATS
    /* The rest of the time the CPU sleeps (`diag tasks`). */
    {"sys.awake", "sys", NULL, "%", 1, SRC_TELEMETRY, TELEM_FIELD_SYS_AWAKE, NULL},
#endif
};

#define FIELD_COUNT (sizeof(kFields) / sizeof(kFields[0]))

/* ---- one output line at a time ----
   Built whole, then written once: usb_cdc_write() waits for each write to
   go out, so a line in pieces would cost a USB frame per piece. Static,
   not on the CLI task's stack; only the CLI task touches it. */

/* Room for a telem line with every value at its longest: 12 characters of
   name (the longest is 11), 12 of value ("-2000.000000") and 4 of
   punctuation per field, and the line's own ends. The other lines have a
   fixed set of values and fit in LINE_MIN. */
#define LINE_MIN 256U
#define LINE_TELEM (24U + 28U * FIELD_COUNT)

static char s_line[LINE_TELEM > LINE_MIN ? LINE_TELEM : LINE_MIN];
static size_t s_len;

static void ln_start(void) {
    s_len = 0;
    s_line[0] = '\0';
}

static void ln_add(char const *fmt, ...) {
    if (s_len >= sizeof(s_line)) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int const n = vsnprintf(s_line + s_len, sizeof(s_line) - s_len, fmt, ap);
    va_end(ap);
    if (n > 0) {
        s_len += (size_t)n;
    }
}

/* Ends the line and sends it. A line that didn't fit is dropped whole: a
   client would only discard it as broken JSON anyway. */
static void ln_send(void) {
    if (s_len + 2U >= sizeof(s_line)) {
        return;
    }
    ln_add("\r\n");
    shell_print(s_line);
}

/* A float with dp decimals, without %f (newlib-nano's printf has none). */
static void ln_fixed(float value, uint8_t dp) {
    static int32_t const kScale[] = {1, 10, 100, 1000, 10000, 100000, 1000000};
    if (dp > 6U) {
        dp = 6U;
    }
    float const scaled = value * (float)kScale[dp];
    if (scaled > 2.0e9f || scaled < -2.0e9f) {
        ln_add("null");
        return;
    }
    int32_t const r = (int32_t)(scaled + (scaled >= 0.0f ? 0.5f : -0.5f));
    uint32_t const mag = r < 0 ? (uint32_t)(-(int64_t)r) : (uint32_t)r;
    if (dp == 0U) {
        ln_add("%s%lu", r < 0 ? "-" : "", (unsigned long)mag);
        return;
    }
    ln_add("%s%lu.%0*lu", r < 0 ? "-" : "", (unsigned long)(mag / (uint32_t)kScale[dp]), (int)dp,
           (unsigned long)(mag % (uint32_t)kScale[dp]));
}

/* ---- the session ---- */

static CfgStream s_stream;

static uint32_t now_ms(void) {
    return HAL_GetTick();
}

/* ---- stream lines ---- */

static void send_rc(void) {
    RxFrame f;
    rx_get_latest(&f);
    ln_start();
    ln_add("{\"t\":\"rc\",\"ch\":[");
    for (int i = 0; i < RX_MAX_CHANNELS; i++) {
        ln_add("%s%u", i == 0 ? "" : ",", (unsigned)f.channels[i]);
    }
    ln_add("],\"fs\":%u,\"lost\":%lu,\"age\":%lu,\"frames\":%lu}", f.status == RX_STATUS_OK ? 0U : 1U,
           (unsigned long)f.frame_loss_count, (unsigned long)f.last_frame_age_ms, (unsigned long)f.frame_count);
    ln_send();
}

/* The pulses the servo stage wrote (0 = no pulses), like `diag pipeline`. */
static void send_out(void) {
    ServoFrame f;
    servo_get_latest(&f);
    ln_start();
    ln_add("{\"t\":\"out\",\"us\":[");
    for (int i = 0; i < HELM_SERVO_COUNT; i++) {
        ln_add("%s%u", i == 0 ? "" : ",", (unsigned)f.servos[i]);
    }
    ln_add("]}");
    ln_send();
}

/* One field's current value; false when it has none (failed sensor, no
   fix), sent as null so the client shows a dash, never a 0. */
static bool field_value(LiveField const *f, float *out) {
    switch ((FieldSource)f->source) {
#if HELM_FEATURE_TELEMETRY
    case SRC_TELEMETRY: {
        TelemetryEntry e;
        telemetry_get((TelemetryField)f->telemField, &e);
        *out = e.value;
        return e.status == TELEM_STATUS_OK;
    }
#endif
#if HELM_HAS_BARO
    case SRC_BARO_PRESSURE:
    case SRC_TEMP_BARO: {
        BaroSample b;
        baro_get_latest(&b);
        *out = f->source == SRC_BARO_PRESSURE ? b.pressure_pa : b.temperature_c;
        return b.status == SENSOR_STATUS_OK;
    }
#endif
#if HELM_HAS_IMU
    case SRC_TEMP_IMU: {
        ImuSample s;
        imu_get_latest(&s);
        *out = s.temperature_c;
        return s.status == SENSOR_STATUS_OK;
    }
#endif
#if HELM_HAS_CPU_TEMP
    case SRC_TEMP_CPU:
        return board_cpu_temp_read_c(out);
#endif
    case SRC_PITCH_MODE: {
        MappingFrame m;
        mapping_get_latest(&m);
        *out = (float)m.pitchMode;
        return true;
    }
    case SRC_UPTIME:
        *out = (float)(now_ms() / 1000U);
        return true;
#if HELM_HAS_EXT_I2C
    case SRC_MAG: {
        MagSample m;
        mag_get_latest(&m);
        float const *b = m.field_ut;
        *out = f->telemField < 3U ? b[f->telemField] : sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
        /* STALE: the last measurement, one read ago. */
        return m.status == SENSOR_STATUS_OK || m.status == SENSOR_STATUS_STALE;
    }
#endif
    default:
        return false;
    }
}

static void send_telem(void) {
    ln_start();
    ln_add("{\"t\":\"telem\"");
    for (size_t i = 0; i < FIELD_COUNT; i++) {
        float v = 0.0f;
        ln_add(",\"%s\":", kFields[i].name);
        if (field_value(&kFields[i], &v)) {
            ln_fixed(v, kFields[i].dp);
        } else {
            ln_add("null");
        }
    }
    ln_add("}");
    ln_send();
}

static void stream_poll(void) {
    uint32_t const now = now_ms();
    if (cfg_stream_expired(&s_stream, now)) {
        shell_set_echo(true); /* the client is gone: a person may type next */
        return;
    }
    if (cfg_stream_due(&s_stream, CFG_GROUP_RC, now)) {
        send_rc();
    }
    if (cfg_stream_due(&s_stream, CFG_GROUP_OUT, now)) {
        send_out();
    }
    if (cfg_stream_due(&s_stream, CFG_GROUP_TELEM, now)) {
        send_telem();
    }
}

/* ---- commands ---- */

/* "0=OFF,1=LIMIT" -> ,"choices":[[0,"OFF"],[1,"LIMIT"]] */
static void ln_choices(char const *choices) {
    ln_add(",\"choices\":[");
    char const *p = choices;
    bool first = true;
    while (*p != '\0') {
        char const *eq = strchr(p, '=');
        if (eq == NULL) {
            break;
        }
        char const *comma = strchr(eq, ',');
        int const labelLen = comma != NULL ? (int)(comma - eq - 1) : (int)strlen(eq + 1);
        ln_add("%s[%.*s,\"%.*s\"]", first ? "" : ",", (int)(eq - p), p, labelLen, eq + 1);
        first = false;
        if (comma == NULL) {
            break;
        }
        p = comma + 1;
    }
    ln_add("]");
}

static void cmd_fields(void) {
    for (size_t i = 0; i < FIELD_COUNT; i++) {
        LiveField const *f = &kFields[i];
        ln_start();
        ln_add("{\"t\":\"field\",\"name\":\"%s\",\"group\":\"%s\"", f->name, f->group);
        if (f->kind != NULL) {
            ln_add(",\"kind\":\"%s\"", f->kind);
        }
        if (f->unit != NULL) {
            ln_add(",\"unit\":\"%s\"", f->unit);
        }
        if (f->dp > 0U) {
            ln_add(",\"dp\":%u", (unsigned)f->dp);
        }
        if (f->choices != NULL) {
            ln_choices(f->choices);
        }
        ln_add("}");
        ln_send();
    }
    ln_start();
    ln_add("{\"t\":\"end\",\"n\":%u}", (unsigned)FIELD_COUNT);
    ln_send();
}

static void cmd_stream(char const *args) {
    char bad[16];
    CfgStreamResult const r = cfg_stream_apply(&s_stream, args, now_ms(), bad, sizeof(bad));
    ln_start();
    if (r == CFG_STREAM_OK) {
        ln_add("{\"t\":\"stream\",\"status\":\"ok\",\"rates\":{");
        bool first = true;
        for (int g = 0; g < CFG_GROUP_COUNT; g++) {
            if (s_stream.hz[g] != 0U) {
                ln_add("%s\"%s\":%u", first ? "" : ",", g_cfgGroupNames[g], (unsigned)s_stream.hz[g]);
                first = false;
            }
        }
        ln_add("}}");
    } else if (r == CFG_STREAM_ERR_GROUP) {
        ln_add("{\"t\":\"stream\",\"status\":\"rejected\",\"code\":\"unknown_group\",\"group\":\"%s\"}", bad);
    } else {
        ln_add("{\"t\":\"stream\",\"status\":\"rejected\",\"code\":\"format\"}");
    }
    ln_send();
}

void cfg_live_init(void) {
    cfg_stream_reset(&s_stream);
    shell_set_poll(stream_poll);
}

void cfg_live_touch(void) {
    cfg_stream_touch(&s_stream, now_ms());
}

void cfg_live_print_info(void) {
    shell_print(",\"stream\":[");
    for (int g = 0; g < CFG_GROUP_COUNT; g++) {
        shell_print(g == 0 ? "\"" : ",\"");
        shell_print(g_cfgGroupNames[g]);
        shell_print("\"");
    }
    shell_print("]");
}

bool cfg_live_command(char const *args) {
    if (strcmp(args, "mode") == 0) {
        /* Echo off until the session lapses: input isn't copied back into
           what the client reads. */
        shell_set_echo(false);
        shell_print("{\"t\":\"mode\",\"status\":\"ok\"}\r\n");
        return true;
    }
    if (strcmp(args, "ping") == 0) {
        shell_print("{\"t\":\"pong\"}\r\n");
        return true;
    }
    if (strcmp(args, "fields") == 0) {
        cmd_fields();
        return true;
    }
    if (strncmp(args, "stream ", 7) == 0) {
        cmd_stream(args + 7);
        return true;
    }
    return false;
}

#endif /* HELM_FEATURE_CLI && HELM_FEATURE_PARAMS_PERSIST */
