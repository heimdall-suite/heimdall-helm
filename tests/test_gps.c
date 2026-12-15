/* PC tests for lib/sensors/gps.c (#107): NMEA checksum, GGA and RMC
   parsing, empty fields, talker IDs, broken lines, the silence timeout and
   which port is bound. The two reference sentences (checksums 47 and 6A)
   are the textbook NMEA examples, not made by this code. gps.c is included
   whole and runs as its task, one 100 ms pass at a time. */
#include "gps.c"

#include <math.h>
#include <stdio.h>

#include "fake_rtos.h"

static int failures;

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

static void near(char const *what, double got, double want, double tolerance) {
    bool const ok = fabs(got - want) <= tolerance;
    printf("%s %s: %.6f (want %.6f +- %g)\n", ok ? "  ok  " : " FAIL ", what, got, want, tolerance);
    failures += ok ? 0 : 1;
}

/* ---- The board's GPS UART ---- */

static char rx[1024];
static size_t rxLen, rxPos;
static int initCalls;
static uint8_t initPort;

bool board_gps_uart_init(uint8_t portIndex) {
    initCalls++;
    initPort = portIndex;
    return portIndex == 1U || portIndex == 2U; /* B or C, as matek_h743 */
}

bool board_gps_uart_available(void) {
    return rxPos < rxLen;
}

uint8_t board_gps_uart_read_byte(void) {
    return (uint8_t)rx[rxPos++];
}

uint32_t board_gps_uart_dropped(void) {
    return 0;
}

/* ---- A u-blox NEO-M9N on the other end, for `gps setup` ----
   It answers at once, straight into gps_process_byte() as if the GPS task
   had read it: in a single-threaded test nothing else would. */

static bool moduleSilent;        /* no UBX answers at all */
static uint8_t moduleNakLayers;  /* NAK a VALSET writing to any of these */
static uint8_t lastValset[256];
static uint16_t lastValsetLen;
static int valsets;

static void module_says(uint8_t cls, uint8_t id, uint8_t const *payload, uint16_t len) {
    static uint8_t f[UBX_OVERHEAD + 200];
    uint16_t const n = ubx_frame(cls, id, payload, len, f, sizeof(f));
    char const *nmea = "$GNTXT,01,01,02,in between*00\r\n"; /* bad checksum, harmless */
    for (char const *c = nmea; *c != '\0'; c++) {
        gps_process_byte((uint8_t)*c);
    }
    for (uint16_t i = 0; i < n; i++) {
        gps_process_byte(f[i]);
    }
}

bool board_gps_uart_write(uint8_t const *data, uint16_t len) {
    if (moduleSilent || len < UBX_OVERHEAD) {
        return true;
    }
    if (data[2] == UBX_CLASS_MON && data[3] == UBX_ID_MON_VER) {
        static uint8_t ver[100];
        memset(ver, 0, sizeof(ver));
        strcpy((char *)ver, "ROM SPG 4.04 (7f89f7)");
        strcpy((char *)ver + 30, "00190000");
        strcpy((char *)ver + 40, "PROTVER=32.01");
        strcpy((char *)ver + 70, "MOD=NEO-M9N");
        module_says(UBX_CLASS_MON, UBX_ID_MON_VER, ver, sizeof(ver));
    } else if (data[2] == UBX_CLASS_CFG && data[3] == UBX_ID_CFG_VALSET) {
        valsets++;
        lastValsetLen = len < sizeof(lastValset) ? len : (uint16_t)sizeof(lastValset);
        memcpy(lastValset, data, lastValsetLen);
        uint8_t const layers = data[7];
        uint8_t const which[2] = {UBX_CLASS_CFG, UBX_ID_CFG_VALSET};
        module_says(UBX_CLASS_ACK, (layers & moduleNakLayers) ? UBX_ID_ACK_NAK : UBX_ID_ACK_ACK, which, 2);
    }
    return true;
}

static TaskFunction_t task;

/* Queues `text` on the UART and runs the task `passes` times (100 ms each). */
static GpsFix run(char const *text, int passes) {
    rxLen = strlen(text);
    memcpy(rx, text, rxLen);
    rxPos = 0;
    fake_run_task(task, passes);
    GpsFix f;
    gps_get_latest(&f);
    return f;
}

/* "$" + body + "*" + checksum + CRLF, for sentences made up here. */
static char const *sentence(char const *body) {
    static char out[160];
    uint8_t x = 0;
    for (char const *p = body; *p != '\0'; p++) {
        x ^= (uint8_t)*p;
    }
    snprintf(out, sizeof(out), "$%s*%02X\r\n", body, x);
    return out;
}

static char const kGga[] = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47\r\n";
static char const kRmc[] = "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A\r\n";

static void test_reference(void) {
    GpsFix f = run(kGga, 1);
    check("GGA: fix OK", f.status == SENSOR_STATUS_OK && f.alive);
    near("GGA: latitude 48 deg 07.038' N", f.latitude_deg, 48.1173, 1e-5);
    near("GGA: longitude 11 deg 31.000' E", f.longitude_deg, 11.516667, 1e-5);
    near("GGA: altitude 545.4 m", f.altitude_m, 545.4, 1e-3);
    check("GGA: 8 satellites", f.satellites == 8U);

    f = run(kRmc, 1);
    near("RMC: 22.4 knots -> 11.5235 m/s", f.speed_mps, 22.4 * 0.514444, 1e-4);
    near("RMC: course 84.4 degrees", f.course_deg, 84.4, 1e-4);
    check("RMC doesn't change the fix", f.status == SENSOR_STATUS_OK);
    check("RMC: UTC 1994-03-23 12:35:19", f.time_valid && f.utc_year == 94 && f.utc_month == 3 && f.utc_day == 23 &&
                                              f.utc_hour == 12 && f.utc_min == 35 && f.utc_sec == 19);
}

static void test_time(void) {
    GpsFix f = run(sentence("GNRMC,235959.90,A,4807.038,N,01131.000,E,0.0,,311226,,,A"), 1);
    near("RMC standing still: empty course reads 0", f.course_deg, 0.0, 1e-6);
    check("23:59:59.90 on 2026-12-31: seconds truncated", f.time_valid && f.utc_hour == 23 && f.utc_sec == 59 &&
                                                              f.utc_year == 26 && f.utc_month == 12 && f.utc_day == 31);
    f = run(sentence("GNRMC,000000.00,V,,,,,,,020126,,,N"), 1);
    check("void RMC: time not valid", !f.time_valid);
    run(kRmc, 1);
    f = run(sentence("GNRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,231394,003.1,W"), 1);
    check("month 13: not valid", !f.time_valid);
    run(kRmc, 1);
    f = run(sentence("GNRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,,003.1,W"), 1);
    check("no date: not valid", !f.time_valid);
    run(kRmc, 1);
    f = run(sentence("GNRMC,1235,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W"), 1);
    check("short time field: not valid", !f.time_valid);
    f = run(kRmc, 1);
    check("a valid RMC again: valid", f.time_valid);
}

static void test_parsing(void) {
    uint32_t bytes, valid0, valid, dropped;
    gps_get_counters(&bytes, &valid0, &dropped);

    GpsFix f = run(sentence("GNGGA,000000,3351.000,S,15112.000,W,1,05,1.0,10.0,M,,M,,"), 1);
    near("$GN talker, south: latitude -33.85", f.latitude_deg, -33.85, 1e-5);
    near("west: longitude -151.2", f.longitude_deg, -151.2, 1e-5);

    char bad[sizeof(kGga)];
    memcpy(bad, kGga, sizeof(kGga));
    bad[20] = '9'; /* changes the latitude, not the checksum */
    gps_get_counters(&bytes, &valid0, &dropped);
    f = run(bad, 1);
    gps_get_counters(&bytes, &valid, &dropped);
    check("bad checksum: dropped, previous fix kept", valid == valid0 && fabs((double)f.latitude_deg + 33.85) < 1e-5);

    f = run("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,\r\n", 1);
    check("no checksum at all: dropped", fabs((double)f.latitude_deg + 33.85) < 1e-5);

    f = run(sentence("GPGGA,123519,,,,,0,03,,,M,,M,,"), 1);
    check("no fix yet: FAILED, but 3 satellites and alive",
          f.status == SENSOR_STATUS_FAILED && f.satellites == 3U && f.alive);

    f = run(sentence("GPGGA,123519,4807.038,N,,,1,04,0.9,545.4,M,,M,,"), 1);
    check("quality 1 but no longitude: FAILED", f.status == SENSOR_STATUS_FAILED);

    run(kGga, 1);
    run(kRmc, 1);
    f = run(sentence("GPRMC,123520,V,,,,,099.0,,230394,,"), 1);
    near("void RMC: speed kept", f.speed_mps, 22.4 * 0.514444, 1e-4);

    gps_get_counters(&bytes, &valid0, &dropped);
    run(sentence("GPGSV,3,1,11,03,03,111,00,04,15,270,00,06,01,010,00,13,06,292,00"), 1);
    gps_get_counters(&bytes, &valid, &dropped);
    check("other sentences: counted, nothing else", valid == valid0 + 1);
}

static void test_broken_lines(void) {
    run(sentence("GPGGA,000000,1000.000,N,02000.000,E,1,05,1.0,1.0,M,,M,,"), 1);

    /* Starting in the middle of a sentence: the tail is ignored. */
    GpsFix f = run("38,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47\r\n", 1);
    near("mid-sentence start: ignored", f.latitude_deg, 10.0, 1e-5);

    /* A sentence cut off by a new '$': only the second one counts. */
    char cut[300];
    snprintf(cut, sizeof(cut), "$GPGGA,123519,4807.0%s", kGga);
    f = run(cut, 1);
    near("cut off by '$': the next sentence parses", f.latitude_deg, 48.1173, 1e-5);

    /* A line longer than the buffer is dropped, then '$' resyncs. */
    char lng[400];
    memset(lng, 'A', sizeof(lng));
    lng[0] = '$';
    snprintf(lng + 200, sizeof(lng) - 200, "%s", sentence("GPGGA,000000,1000.000,N,02000.000,E,1,05,1.0,1.0,M,,M,,"));
    f = run(lng, 1);
    near("overlong line dropped, next sentence parsed", f.latitude_deg, 10.0, 1e-5);

    /* A sentence split over two passes still parses. */
    size_t const half = strlen(kGga) / 2;
    char first[128];
    memcpy(first, kGga, half);
    first[half] = '\0';
    run(first, 1);
    f = run(kGga + half, 1);
    near("split over two reads: parsed", f.latitude_deg, 48.1173, 1e-5);
}

static void test_silence(void) {
    run(kRmc, 1);
    GpsFix f = run(kGga, 1);
    check("fresh GGA: OK", f.status == SENSOR_STATUS_OK && f.time_valid);
    f = run("", 25);
    check("2.5 s without GGA: still OK", f.status == SENSOR_STATUS_OK && f.alive);
    f = run("", 1);
    check("2.6 s: FAILED, not alive", f.status == SENSOR_STATUS_FAILED && !f.alive);
    check("2.6 s: time not valid either", !f.time_valid);
    f = run(kGga, 1);
    check("GGA again: OK", f.status == SENSOR_STATUS_OK);
}

static void test_binding(void) {
    initCalls = 0;
    run("", 0);
    check("default (port C, direct): binds port C", initCalls == 1 && initPort == 2U);

    param_set_checked(PARAM_GPS_SOURCE, PARAM_PORT_SOURCE_NONE);
    initCalls = 0;
    gps_uart_bound = false;
    GpsFix const before = run("", 1);
    GpsFix const f = run(kGga, 1);
    check("source none: no port bound, nothing read", initCalls == 0 && rxPos == 0 &&
                                                          f.satellites == before.satellites);

    param_set_checked(PARAM_GPS_SOURCE, PARAM_PORT_SOURCE_DIRECT);
    check("gps.port = D (a UART, free)", param_set_port(PARAM_GPS_PORT, 3U, PARAM_PORT_TRANSPORT_UART) == PARAM_OK);
    initCalls = 0;
    run("", 0);
    check("port D, which the board can't give GPS: not bound", initCalls == 1 && initPort == 3U && !gps_uart_bound);
}

static uint32_t count_of(char const *id) {
    GpsSentenceCount counts[GPS_MAX_SENTENCE_IDS];
    uint32_t other, since;
    uint8_t const n = gps_get_sentence_counts(counts, GPS_MAX_SENTENCE_IDS, &other, &since);
    for (uint8_t i = 0; i < n; i++) {
        if (strcmp(counts[i].id, id) == 0) {
            return counts[i].count;
        }
    }
    return 0;
}

/* Runs before test_binding(), which leaves the GPS unbound. */
static void test_sentence_stats(void) {
    uint32_t const gga = count_of("GPGGA");
    uint32_t const gsv = count_of("GPGSV");
    run(kGga, 1);
    run(kGga, 1);
    char bad[sizeof(kGga)];
    memcpy(bad, kGga, sizeof(kGga));
    bad[20] = '9';
    run(bad, 1);
    check("GPGGA counted per valid sentence, not for a bad checksum", count_of("GPGGA") == gga + 2U);
    check("GPGSV counted by its full ID", count_of("GPGSV") == gsv);
    run(sentence("GLGSV,1,1,00"), 1);
    check("a new talker gets its own row", count_of("GLGSV") == 1U);

    /* More IDs than the table holds: the rest go to `other`. */
    char many[2000] = "";
    for (int i = 0; i < GPS_MAX_SENTENCE_IDS + 4; i++) {
        char body[16];
        snprintf(body, sizeof(body), "Z%02dXX,1", i);
        strcat(many, sentence(body));
    }
    run(many, 1);
    GpsSentenceCount counts[GPS_MAX_SENTENCE_IDS];
    uint32_t other = 0, since = 0;
    uint8_t const n = gps_get_sentence_counts(counts, GPS_MAX_SENTENCE_IDS, &other, &since);
    check("table full at GPS_MAX_SENTENCE_IDS", n == GPS_MAX_SENTENCE_IDS);
    check("the rest counted as other", other > 0U);
    check("a copy can be smaller than the table", gps_get_sentence_counts(counts, 2, &other, &since) == 2);

    /* Module texts, as a u-blox sends them at power-on. */
    run(sentence("GNTXT,01,01,02,u-blox AG - www.u-blox.com"), 1);
    run(sentence("GNTXT,01,01,02,HW UBX-M8030 00080000"), 1);
    run(sentence("GNTXT,01,01,02,u-blox AG - www.u-blox.com"), 1);
    char texts[GPS_MAX_TEXTS][GPS_TEXT_LEN];
    uint8_t t = gps_get_texts(texts, GPS_MAX_TEXTS);
    check("two different texts kept, a repeat ignored", t == 2 && strcmp(texts[0], "u-blox AG - www.u-blox.com") == 0 &&
                                                          strcmp(texts[1], "HW UBX-M8030 00080000") == 0);
    /* Enough further texts to push the first one out. */
    for (int i = 0; i < GPS_MAX_TEXTS - 2; i++) {
        char body[48];
        snprintf(body, sizeof(body), "GNTXT,01,01,02,line %d", i);
        run(sentence(body), 1);
    }
    run(sentence("GNTXT,01,01,02,PROTVER=18.00 and a text far longer than the forty-seven characters kept"), 1);
    t = gps_get_texts(texts, GPS_MAX_TEXTS);
    check("only the last GPS_MAX_TEXTS kept, oldest first",
          t == GPS_MAX_TEXTS && strcmp(texts[0], "HW UBX-M8030 00080000") == 0);
    check("a long text cut to 47 characters", strlen(texts[t - 1]) == GPS_TEXT_LEN - 1 &&
                                                   strncmp(texts[t - 1], "PROTVER=18.00", 13) == 0);
    check("a copy can be smaller than the list", gps_get_texts(texts, 3) == 3 &&
                                                     strcmp(texts[0], "HW UBX-M8030 00080000") == 0);
}

static char printed[1024];

static void capture(char const *line) {
    strncat(printed, line, sizeof(printed) - strlen(printed) - 1);
}

/* The value VALSET carries for `key`, from the last one sent. -1 if absent. */
static long valset_value(uint32_t key) {
    uint16_t const len = (uint16_t)(lastValset[4] | (lastValset[5] << 8));
    uint8_t const *p = lastValset + 6 + 4; /* past the header and version/layers/reserved */
    uint8_t const *end = lastValset + 6 + len;
    while (p + 4 <= end) {
        uint32_t const k = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        uint8_t const size = ((k >> 28) & 7U) == 3U ? 2U : 1U;
        long const v = size == 2U ? (long)(p[4] | (p[5] << 8)) : (long)p[4];
        if (k == key) {
            return v;
        }
        p += 4 + size;
    }
    return -1;
}

/* Runs while the GPS is bound (before test_binding()). */
static void test_setup(void) {
    printed[0] = '\0';
    valsets = 0;
    moduleSilent = false;
    moduleNakLayers = UBX_LAYER_FLASH; /* no flash: falls back to battery-backed RAM */
    bool const ok = gps_setup(capture);
    printf("%s", printed);
    check("gps setup: ok", ok);
    check("names the module from MON-VER", strstr(printed, "00190000 | ROM SPG 4.04 (7f89f7) | PROTVER=32.01; MOD=NEO-M9N") != NULL);
    check("flash refused: retried with battery-backed RAM", valsets == 2 && strstr(printed, "battery-backed") != NULL);
    check("last VALSET to RAM and BBR", lastValset[7] == (UBX_LAYER_RAM | UBX_LAYER_BBR));
    check("GGA and RMC on", valset_value(UBX_KEY_NMEA_GGA_UART1) == 1 && valset_value(UBX_KEY_NMEA_RMC_UART1) == 1);
    check("GSV, GSA, GLL, VTG off",
          valset_value(UBX_KEY_NMEA_GSV_UART1) == 0 && valset_value(UBX_KEY_NMEA_GSA_UART1) == 0 &&
              valset_value(UBX_KEY_NMEA_GLL_UART1) == 0 && valset_value(UBX_KEY_NMEA_VTG_UART1) == 0);
    check("10 Hz, sea model", valset_value(UBX_KEY_RATE_MEAS) == 100 && valset_value(UBX_KEY_NAVSPG_DYNMODEL) == 5);

    printed[0] = '\0';
    valsets = 0;
    moduleNakLayers = 0;
    check("with flash: saved there, one VALSET", gps_setup(capture) && valsets == 1 && strstr(printed, "saved to flash"));

    printed[0] = '\0';
    moduleNakLayers = UBX_LAYER_RAM | UBX_LAYER_BBR | UBX_LAYER_FLASH;
    check("NAK on every layer: fails, says so", !gps_setup(capture) && strstr(printed, "refused"));

    printed[0] = '\0';
    moduleSilent = true;
    check("no answer: fails, says to check the wiring", !gps_setup(capture) && strstr(printed, "no answer"));
    moduleSilent = false;

    GpsFix const f = run(kGga, 1);
    check("NMEA still parses after UBX traffic", f.status == SENSOR_STATUS_OK);

    gps_uart_bound = false;
    printed[0] = '\0';
    check("no port bound: fails, says so", !gps_setup(capture) && strstr(printed, "no GPS port bound"));
    gps_uart_bound = true;
}

int main(void) {
    params_init();
    gps_start();
    task = fake_last_task;
    GpsFix f;
    gps_get_latest(&f);
    check("before anything: FAILED", f.status == SENSOR_STATUS_FAILED);
    test_reference();
    test_time();
    test_parsing();
    test_broken_lines();
    test_silence();
    test_sentence_stats();
    test_setup();
    test_binding();
    printf("%s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
