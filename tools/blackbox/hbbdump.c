/* Reads a Helm blackbox log (#43) with lib/blackbox/hbb.c: prints the
   header, a summary and any gaps, and with -o writes CSVs.

   Build:  gcc -O2 -Ilib/blackbox tools/blackbox/hbbdump.c lib/blackbox/hbb.c -o hbbdump
   Use:    hbbdump run1.hbb [-o run1] [-p]
     -o run1  run1_imu.csv (every sample, chip axes, g and deg/s) and
              run1_state.csv (one row per servo frame)
     -p       the params the log was written with
   See tools/blackbox/README.md. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hbb.h"

static uint8_t *read_file(char const *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long const n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *data = malloc(n > 0 ? (size_t)n : 1U);
    *size = data != NULL ? fread(data, 1, (size_t)n, f) : 0U;
    fclose(f);
    return data;
}

static FILE *open_csv(char const *prefix, char const *suffix, char const *columns) {
    char path[512];
    snprintf(path, sizeof(path), "%s_%s.csv", prefix, suffix);
    FILE *f = fopen(path, "w");
    if (f == NULL) {
        fprintf(stderr, "can't write %s\n", path);
        exit(1);
    }
    fprintf(f, "%s\n", columns);
    printf("writing %s\n", path);
    return f;
}

int main(int argc, char **argv) {
    char const *path = NULL;
    char const *prefix = NULL;
    int showParams = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            prefix = argv[++i];
        } else if (strcmp(argv[i], "-p") == 0) {
            showParams = 1;
        } else {
            path = argv[i];
        }
    }
    if (path == NULL) {
        fprintf(stderr, "usage: hbbdump <log.hbb> [-o prefix] [-p]\n");
        return 2;
    }
    size_t size = 0U;
    uint8_t *data = read_file(path, &size);
    if (data == NULL) {
        fprintf(stderr, "can't read %s\n", path);
        return 1;
    }

    FILE *imuCsv = NULL;
    FILE *stateCsv = NULL;
    HbbHeader h;
    memset(&h, 0, sizeof(h));
    int haveHeader = 0;
    unsigned long records = 0, unknown = 0, imuRecords = 0, states = 0, overflows = 0, gaps = 0, badSamples = 0;
    unsigned long long samples = 0, missing = 0;
    uint32_t nextSample = 0, firstMs = 0, lastMs = 0;
    int haveSample = 0;
    HbbStats lastStats;
    memset(&lastStats, 0, sizeof(lastStats));

    size_t pos = 0U;
    HbbRecord rec;
    while (hbb_next(data, size, &pos, &rec)) {
        records++;
        if (rec.type == HBB_HEADER) {
            if (!hbb_get_header(&rec, &h)) {
                fprintf(stderr, "bad header\n");
                return 1;
            }
            haveHeader = 1;
            printf("board %s, firmware %s, format %u\n", h.board, h.firmware, (unsigned)h.version);
            printf("IMU %lu Hz configured, %.3f Hz measured; servo frame %lu us; calibrated %s\n",
                   (unsigned long)h.imuRateHz, (double)h.imuMeasuredMilliHz / 1000.0, (unsigned long)h.framePeriodUs,
                   h.calibrated ? "yes" : "no");
            printf("gyro bias (chip axes, deg/s) %.3f %.3f %.3f\n", (double)h.gyroBiasDps[0], (double)h.gyroBiasDps[1],
                   (double)h.gyroBiasDps[2]);
            printf("rotation chip -> boat:\n");
            for (int r = 0; r < 3; r++) {
                printf("  %8.5f %8.5f %8.5f\n", (double)h.rotation[r][0], (double)h.rotation[r][1],
                       (double)h.rotation[r][2]);
            }
            if (prefix != NULL) {
                imuCsv = open_csv(prefix, "imu", "sample,tick_ms,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps");
                stateCsv = open_csv(prefix, "state",
                                    "tick_ms,pitch_deg,roll_deg,pitch_dps,roll_dps,att_status,trust,rx_status,"
                                    "pitch_mode,pitch_target,ch1,ch2,ch3,ch4,ch5,ch6,ch7,ch8,ch9,ch10,ch11,ch12,"
                                    "ch13,ch14,ch15,ch16,s1,s2,s3,s4,s5,s6,s7,s8,link,rssi1,rssi2,lq,snr");
            }
        } else if (rec.type == HBB_PARAMS && showParams) {
            uint16_t count = 0U;
            hbb_get_params(&rec, &count);
            size_t ppos = 0U;
            char name[64];
            uint32_t value = 0U;
            while (hbb_param_next(&rec, &ppos, name, sizeof(name), &value)) {
                printf("  %s = %ld\n", name, (long)(int32_t)value);
            }
        } else if (rec.type == HBB_IMU) {
            HbbImu imu;
            if (!hbb_get_imu(&rec, &imu)) {
                continue;
            }
            imuRecords++;
            overflows += imu.overflowed ? 1U : 0U;
            if (haveSample && imu.first != nextSample) {
                gaps++;
                missing += (uint32_t)(imu.first - nextSample);
                printf("gap at %lu ms: samples %lu to %lu missing%s\n", (unsigned long)imu.tickMs,
                       (unsigned long)nextSample, (unsigned long)imu.first - 1UL,
                       imu.overflowed ? " (chip FIFO full)" : "");
            }
            if (!haveSample) {
                firstMs = imu.tickMs;
            }
            haveSample = 1;
            lastMs = imu.tickMs;
            nextSample = imu.first + imu.count;
            samples += imu.count;
            for (uint16_t i = 0; i < imu.count; i++) {
                int16_t v[6];
                hbb_imu_sample(&imu, i, v);
                if (v[0] == HBB_NO_DATA) {
                    badSamples++;
                    continue;
                }
                if (imuCsv != NULL) {
                    fprintf(imuCsv, "%lu,%lu,%.5f,%.5f,%.5f,%.4f,%.4f,%.4f\n", (unsigned long)(imu.first + i),
                            (unsigned long)imu.tickMs, (double)(v[0] * h.accelGPerLsb),
                            (double)(v[1] * h.accelGPerLsb), (double)(v[2] * h.accelGPerLsb),
                            (double)(v[3] * h.gyroDpsPerLsb), (double)(v[4] * h.gyroDpsPerLsb),
                            (double)(v[5] * h.gyroDpsPerLsb));
                }
            }
        } else if (rec.type == HBB_STATE) {
            HbbState s;
            if (!hbb_get_state(&rec, &s)) {
                continue;
            }
            states++;
            if (stateCsv != NULL) {
                fprintf(stateCsv, "%lu,%.2f,%.2f,%.1f,%.1f,%u,%.3f,%u,%u,%u", (unsigned long)s.tickMs,
                        (double)s.pitchDeg, (double)s.rollDeg, (double)s.pitchRateDps, (double)s.rollRateDps,
                        (unsigned)s.attitudeStatus, (double)s.trust, (unsigned)s.rxStatus, (unsigned)s.pitchMode,
                        (unsigned)s.pitchTarget);
                for (unsigned i = 0; i < HBB_MAX_CHANNELS; i++) {
                    fprintf(stateCsv, ",%u", i < s.channelCount ? (unsigned)s.channels[i] : 0U);
                }
                for (unsigned i = 0; i < HBB_MAX_SERVOS; i++) {
                    fprintf(stateCsv, ",%u", i < s.servoCount ? (unsigned)s.servos[i] : 0U);
                }
                fprintf(stateCsv, ",%u,%d,%d,%u,%d\n", s.linkValid ? 1U : 0U, s.rssi1Dbm, s.rssi2Dbm,
                        (unsigned)s.linkQuality, s.snrDb);
            }
        } else if (rec.type == HBB_STATS) {
            hbb_get_stats(&rec, &lastStats);
        } else if (rec.type != HBB_PARAMS) {
            unknown++;
        }
    }

    if (!haveHeader) {
        fprintf(stderr, "no header: not a Helm blackbox log?\n");
    }
    double const seconds = (double)(lastMs - firstMs) / 1000.0;
    printf("%lu records (%lu unknown), %lu bytes of %lu read%s\n", records, unknown, (unsigned long)pos,
           (unsigned long)size, pos < size ? ", the rest cut off mid-record" : "");
    printf("IMU: %llu samples in %lu reads over %.1f s (%.1f per s); %lu gaps, %llu samples missing; %lu chip FIFO "
           "overflows; %lu samples the chip didn't deliver\n",
           samples, imuRecords, seconds, seconds > 0.0 ? (double)samples / seconds : 0.0, gaps, missing, overflows,
           badSamples);
    printf("state: %lu frames (%.1f per s)\n", states, seconds > 0.0 ? (double)states / seconds : 0.0);
    printf("dropped on the board: %lu records, %lu bytes in the buffer; %lu bytes for want of flash\n",
           (unsigned long)lastStats.droppedRecords, (unsigned long)lastStats.droppedBytes,
           (unsigned long)lastStats.flashDroppedBytes);
    if (imuCsv != NULL) {
        fclose(imuCsv);
    }
    if (stateCsv != NULL) {
        fclose(stateCsv);
    }
    free(data);
    return 0;
}
