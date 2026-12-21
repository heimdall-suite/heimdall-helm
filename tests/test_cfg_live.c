/* PC test for lib/cli/cfg_live.c (#71): every line a client asks for is
   sent, with every value at its longest. A line that doesn't fit its
   buffer is dropped without a word, so a new field could make all live
   values disappear in the configurator. */
#include "board_features.h"

/* Every field there is, more than any one board has. */
#undef HELM_FEATURE_ATTITUDE
#define HELM_FEATURE_ATTITUDE 1
#define HELM_FEATURE_CLI 1
#define HELM_FEATURE_TELEMETRY 1
#define HELM_FEATURE_BLACKBOX 1
#define HELM_HAS_IMU 1
#define HELM_HAS_BARO 1
#define HELM_HAS_CPU_TEMP 1
#define configGENERATE_RUN_TIME_STATS 1

#include "cfg_live.c"

static int failures;

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

/* What was printed since the last clear. */
static char printed[8192];

void shell_print(char const *str) {
    strncat(printed, str, sizeof(printed) - strlen(printed) - 1U);
}

void shell_set_echo(bool on) {
    (void)on;
}

void shell_set_poll(ShellPollFn fn) {
    (void)fn;
}

uint32_t HAL_GetTick(void) {
    return 0xFFFFFFFFU;
}

/* The longest a value prints: just inside ln_fixed()'s limit. */
static float longest;

void telemetry_get(TelemetryField field, TelemetryEntry *out) {
    bool const position = field == TELEM_FIELD_GPS_LATITUDE || field == TELEM_FIELD_GPS_LONGITUDE;
    out->value = position ? -1999.0f : longest;
    out->status = TELEM_STATUS_OK;
}

void baro_get_latest(BaroSample *out) {
    out->pressure_pa = longest;
    out->temperature_c = longest;
    out->status = SENSOR_STATUS_OK;
}

void imu_get_latest(ImuSample *out) {
    memset(out, 0, sizeof(*out));
    out->temperature_c = longest;
    out->status = SENSOR_STATUS_OK;
}

bool board_cpu_temp_read_c(float *out) {
    *out = longest;
    return true;
}

void mag_get_latest(MagSample *out) {
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < 3; i++) {
        out->field_ut[i] = longest;
    }
    out->status = SENSOR_STATUS_OK;
}

void mapping_get_latest(MappingFrame *out) {
    memset(out, 0, sizeof(*out));
}

void rx_get_latest(RxFrame *out) {
    memset(out, 0xFF, sizeof(*out)); /* every number at its longest */
}

void servo_get_latest(ServoFrame *out) {
    memset(out, 0xFF, sizeof(*out));
}

/* One whole line: from { to }, then the line end. */
static bool whole_line(void) {
    size_t const n = strlen(printed);
    return n > 4U && printed[0] == '{' && strcmp(&printed[n - 3U], "}\r\n") == 0 && strchr(printed, '\n') == &printed[n - 1U];
}

static int lines(void) {
    int n = 0;
    for (char const *p = printed; *p != '\0'; p++) {
        n += *p == '\n' ? 1 : 0;
    }
    return n;
}

int main(void) {
    longest = -1.9e8f; /* 1 decimal: -190000000.0 */
    send_telem();
    printf("        (%u fields, %u characters of %u)\n", (unsigned)FIELD_COUNT, (unsigned)strlen(printed),
           (unsigned)sizeof(s_line));
    bool all = true;
    for (size_t i = 0; i < FIELD_COUNT; i++) {
        all = all && strstr(printed, kFields[i].name) != NULL && strlen(kFields[i].name) <= 12U;
    }
    check("telem: every value at its longest: one whole line with every field", whole_line() && all);

    printed[0] = '\0';
    send_rc();
    check("rc: every number at its longest: one whole line", whole_line());

    printed[0] = '\0';
    send_out();
    check("out: every number at its longest: one whole line", whole_line());

    printed[0] = '\0';
    cmd_fields();
    check("fields: a line for each, and the end", lines() == (int)FIELD_COUNT + 1);

    printf(failures ? "FAILED: %d\n" : "All cfg_live tests passed.\n", failures);
    return failures ? 1 : 0;
}
