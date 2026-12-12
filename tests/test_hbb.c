/* PC tests for lib/blackbox/hbb.c (#43): every record written and read
   back, a log cut off mid-record, a record type a reader doesn't know, a
   record that grew, and a buffer too small. */
#include "hbb.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

static bool near(float a, float b, float tol) {
    return fabsf(a - b) <= tol;
}

static uint8_t buf[8192];

static HbbHeader sample_header(void) {
    HbbHeader h;
    memset(&h, 0, sizeof(h));
    strcpy(h.board, "nexus_xr");
    strcpy(h.firmware, "58747ca-dirty");
    h.startMs = 123456U;
    h.imuRateHz = 4000U;
    h.imuMeasuredMilliHz = 4022150U;
    h.framePeriodUs = 20000U;
    h.accelGPerLsb = 1.0f / 2048.0f;
    h.gyroDpsPerLsb = 2000.0f / 32768.0f;
    float const m[3][3] = {{-1, 0, 0}, {0, 1, 0}, {0, 0, -1}};
    memcpy(h.chipToBoard, m, sizeof(m));
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            h.rotation[r][c] = m[r][c] * 0.99f + (float)(r * 3 + c) * 0.001f;
        }
    }
    h.calibrated = true;
    h.gyroBiasDps[0] = -0.109f;
    h.gyroBiasDps[1] = -0.608f;
    h.gyroBiasDps[2] = 0.183f;
    return h;
}

static void test_round_trip(void) {
    HbbWriter w;
    hbb_writer_init(&w, buf, sizeof(buf));

    HbbHeader const h = sample_header();
    check("writes a header", hbb_put_header(&w, &h));

    hbb_params_begin(&w, 3U);
    hbb_params_add(&w, "att.tau", 2000U);
    hbb_params_add(&w, "out1.src", 32U);
    hbb_params_add(&w, "imu.gyro.x", (uint32_t)-109);
    check("writes params", hbb_params_end(&w));

    int16_t raw[80][6];
    for (int i = 0; i < 80; i++) {
        for (int k = 0; k < 6; k++) {
            raw[i][k] = (int16_t)(i * 100 - 4000 + k * 7);
        }
    }
    raw[3][0] = HBB_NO_DATA;
    size_t const before = w.len;
    check("writes 80 IMU samples", hbb_put_imu(&w, 4000000000U, 99U, true, raw, 80U));
    check("in the size it says", w.len - before == hbb_imu_record_bytes(80U));

    HbbState s;
    memset(&s, 0, sizeof(s));
    s.tickMs = 100U;
    s.pitchDeg = 7.25f;
    s.rollDeg = -12.5f;
    s.pitchRateDps = -3.4f;
    s.rollRateDps = 250.1f;
    s.attitudeStatus = 2U;
    s.trust = 0.5f;
    s.rxStatus = 1U;
    s.pitchMode = 2U;
    s.pitchTarget = 1500U;
    s.channelCount = 16U;
    for (int i = 0; i < 16; i++) {
        s.channels[i] = (uint16_t)(172 + i * 100);
    }
    s.servoCount = 5U;
    for (int i = 0; i < 5; i++) {
        s.servos[i] = (uint16_t)(1000 + i * 250);
    }
    s.linkValid = true;
    s.rssi1Dbm = -67;
    s.rssi2Dbm = -71;
    s.linkQuality = 98U;
    s.snrDb = -3;
    s.downRssiDbm = -80;
    s.downLinkQuality = 100U;
    check("writes a state", hbb_put_state(&w, &s));

    HbbStats const st = {500U, 2U, 1944U, 4022150U, 0U};
    check("writes stats", hbb_put_stats(&w, &st));

    /* Read it all back. */
    size_t pos = 0U;
    HbbRecord rec;
    HbbHeader h2;
    check("header back", hbb_next(buf, w.len, &pos, &rec) && hbb_get_header(&rec, &h2));
    check("its fields", h2.version == HBB_VERSION && strcmp(h2.board, "nexus_xr") == 0 &&
                            strcmp(h2.firmware, h.firmware) == 0 && h2.startMs == h.startMs &&
                            h2.imuRateHz == 4000U && h2.imuMeasuredMilliHz == 4022150U && h2.framePeriodUs == 20000U &&
                            h2.accelGPerLsb == h.accelGPerLsb && h2.gyroDpsPerLsb == h.gyroDpsPerLsb &&
                            memcmp(h2.chipToBoard, h.chipToBoard, sizeof(h.chipToBoard)) == 0 &&
                            memcmp(h2.rotation, h.rotation, sizeof(h.rotation)) == 0 && h2.calibrated &&
                            memcmp(h2.gyroBiasDps, h.gyroBiasDps, sizeof(h.gyroBiasDps)) == 0);

    uint16_t count = 0U;
    check("params back", hbb_next(buf, w.len, &pos, &rec) && hbb_get_params(&rec, &count) && count == 3U);
    char name[32];
    uint32_t value = 0U;
    size_t ppos = 0U;
    bool p1 = hbb_param_next(&rec, &ppos, name, sizeof(name), &value) && strcmp(name, "att.tau") == 0 &&
              value == 2000U;
    bool p2 = hbb_param_next(&rec, &ppos, name, sizeof(name), &value) && strcmp(name, "out1.src") == 0 &&
              value == 32U;
    bool p3 = hbb_param_next(&rec, &ppos, name, sizeof(name), &value) && strcmp(name, "imu.gyro.x") == 0 &&
              (int32_t)value == -109;
    check("each param", p1 && p2 && p3 && !hbb_param_next(&rec, &ppos, name, sizeof(name), &value));
    char tiny[4];
    ppos = 0U;
    check("a long name cut to fit", hbb_param_next(&rec, &ppos, tiny, sizeof(tiny), &value) &&
                                        strcmp(tiny, "att") == 0 && value == 2000U);

    HbbImu imu;
    check("IMU back", hbb_next(buf, w.len, &pos, &rec) && hbb_get_imu(&rec, &imu));
    bool same = imu.first == 4000000000U && imu.tickMs == 99U && imu.overflowed && imu.count == 80U;
    for (uint16_t i = 0; i < imu.count && same; i++) {
        int16_t v[6];
        hbb_imu_sample(&imu, i, v);
        same = memcmp(v, raw[i], sizeof(v)) == 0;
    }
    check("every sample, the missing one too", same);

    HbbState s2;
    check("state back", hbb_next(buf, w.len, &pos, &rec) && hbb_get_state(&rec, &s2));
    check("attitude to 0.01 deg and 0.1 deg/s",
          s2.tickMs == 100U && near(s2.pitchDeg, 7.25f, 0.005f) && near(s2.rollDeg, -12.5f, 0.005f) &&
              near(s2.pitchRateDps, -3.4f, 0.05f) && near(s2.rollRateDps, 250.1f, 0.05f) &&
              s2.attitudeStatus == 2U && near(s2.trust, 0.5f, 0.003f));
    check("receiver, outputs and link", s2.rxStatus == 1U && s2.pitchMode == 2U && s2.pitchTarget == 1500U &&
                                            s2.channelCount == 16U && memcmp(s2.channels, s.channels, 32) == 0 &&
                                            s2.servoCount == 5U && memcmp(s2.servos, s.servos, 10) == 0 &&
                                            s2.linkValid && s2.rssi1Dbm == -67 && s2.rssi2Dbm == -71 &&
                                            s2.linkQuality == 98U && s2.snrDb == -3 && s2.downRssiDbm == -80 &&
                                            s2.downLinkQuality == 100U);
    HbbStats st2;
    check("stats back", hbb_next(buf, w.len, &pos, &rec) && hbb_get_stats(&rec, &st2) &&
                            memcmp(&st, &st2, sizeof(st)) == 0);
    check("then the end", !hbb_next(buf, w.len, &pos, &rec) && pos == w.len);

    /* Cut off inside the stats record: everything before it still reads. */
    pos = 0U;
    int n = 0;
    while (hbb_next(buf, w.len - 5U, &pos, &rec)) {
        n++;
    }
    check("a log cut mid-record reads up to it", n == 4);

    /* A type the reader doesn't know is skipped; a wrong-type parse fails. */
    HbbStats junk;
    pos = 0U;
    hbb_next(buf, w.len, &pos, &rec);
    check("a parser refuses another type", !hbb_get_stats(&rec, &junk) && !hbb_get_imu(&rec, &imu));
}

static void test_unknown_and_grown(void) {
    uint8_t log[64];
    size_t n = 0U;
    /* An unknown type 0x55 with 4 bytes, then a stats record with 3 extra
       bytes at its end, as a later version might write. */
    log[n++] = 0x55;
    log[n++] = 4;
    log[n++] = 0;
    memset(&log[n], 0xAB, 4);
    n += 4;
    HbbWriter w;
    hbb_writer_init(&w, &log[n], sizeof(log) - n);
    HbbStats const st = {1U, 2U, 3U, 4U, 5U};
    hbb_put_stats(&w, &st);
    log[n + 1] = (uint8_t)(log[n + 1] + 3);
    memset(&log[n + w.len], 0xEE, 3);
    n += w.len + 3U;

    size_t pos = 0U;
    HbbRecord rec;
    HbbStats got;
    bool const first = hbb_next(log, n, &pos, &rec) && rec.type == 0x55 && rec.len == 4U;
    check("an unknown record is skipped whole", first);
    check("a record that grew still reads", hbb_next(log, n, &pos, &rec) && hbb_get_stats(&rec, &got) &&
                                                memcmp(&got, &st, sizeof(st)) == 0 && pos == n);
}

static void test_too_small(void) {
    uint8_t small[40];
    HbbWriter w;
    hbb_writer_init(&w, small, sizeof(small));
    HbbStats const st = {1U, 2U, 3U, 4U, 5U};
    check("a record fits", hbb_put_stats(&w, &st));
    size_t const len = w.len;
    int16_t raw[2][6] = {{0}};
    check("one that doesn't is refused", !hbb_put_imu(&w, 0U, 0U, false, raw, 2U));
    check("and leaves what was there", w.len == len && !w.overflow);
    check("nor does a second one of 23 bytes in the 17 left", !hbb_put_stats(&w, &st) && w.len == len);
}

int main(void) {
    test_round_trip();
    test_unknown_and_grown();
    test_too_small();
    printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
