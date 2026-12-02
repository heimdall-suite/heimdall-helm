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
    check("RMC doesn't change the fix", f.status == SENSOR_STATUS_OK);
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
    GpsFix f = run(kGga, 1);
    check("fresh GGA: OK", f.status == SENSOR_STATUS_OK);
    f = run("", 25);
    check("2.5 s without GGA: still OK", f.status == SENSOR_STATUS_OK && f.alive);
    f = run("", 1);
    check("2.6 s: FAILED, not alive", f.status == SENSOR_STATUS_FAILED && !f.alive);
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

int main(void) {
    params_init();
    gps_start();
    task = fake_last_task;
    GpsFix f;
    gps_get_latest(&f);
    check("before anything: FAILED", f.status == SENSOR_STATUS_FAILED);
    test_reference();
    test_parsing();
    test_broken_lines();
    test_silence();
    test_sentence_stats();
    test_binding();
    printf("%s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
