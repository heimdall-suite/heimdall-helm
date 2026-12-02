#include "gps.h"

#include "board_features.h"

/* Empty on a board without a board_gps_uart_*() transport (board.h). */
#if HELM_HAS_GPS_UART_TRANSPORT

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "task_priorities.h"
#include "supervisor.h"
#include "board.h"
#if HELM_FEATURE_PARAMS_PERSIST
#include "params.h"
#endif

#define GPS_TASK_PERIOD_MS 100 /* the receive ring must hold what arrives in this time (#83) */

/* NMEA sentences are <=82 chars per spec (NMEA 0183 4.10) -- some margin
   for modules that exceed it slightly. */
#define GPS_LINE_MAX_LEN 96

/* No GGA for this long: unplugged, unpowered or a dead link. The last fix
   must not stay OK then. Modules send GGA at 1 Hz or faster. */
#define GPS_SILENT_MS 2500
#define GPS_MAX_FIELDS 20

static QueueHandle_t gps_queue;
static GpsFix latestFix;
static TickType_t lastGgaTick;

static char lineBuf[GPS_LINE_MAX_LEN];
static uint8_t lineLen;

/* Written only by the GPS task, read by the CLI: a torn read is at worst
   one stale diagnostic number. */
static uint32_t bytesReceivedCount;
static uint32_t validSentenceCount;

/* Sentence mix and module texts (gps.h). Written by the GPS task; the CLI
   copies them inside a critical section, so a text is never half new. */
static GpsSentenceCount sentenceCounts[GPS_MAX_SENTENCE_IDS];
static uint8_t sentenceIdCount;
static uint32_t otherSentenceCount;
static TickType_t firstSentenceTick;
static char texts[GPS_MAX_TEXTS][GPS_TEXT_LEN];
static uint8_t textCount;

__attribute__((noinline)) static void count_sentence(char const *id) {
    if (validSentenceCount == 1U) {
        firstSentenceTick = xTaskGetTickCount();
    }
    for (uint8_t i = 0; i < sentenceIdCount; i++) {
        if (strcmp(sentenceCounts[i].id, id) == 0) {
            sentenceCounts[i].count++;
            return;
        }
    }
    if (sentenceIdCount < GPS_MAX_SENTENCE_IDS && strlen(id) < sizeof(sentenceCounts[0].id)) {
        taskENTER_CRITICAL();
        strcpy(sentenceCounts[sentenceIdCount].id, id);
        sentenceCounts[sentenceIdCount].count = 1U;
        sentenceIdCount++;
        taskEXIT_CRITICAL();
    } else {
        otherSentenceCount++;
    }
}

/* TXT: 1 total, 2 number, 3 severity, 4 text. Keeps the last different
   texts; a repeat of one already kept changes nothing. */
__attribute__((noinline)) static void keep_text(char const *text) {
    for (uint8_t i = 0; i < textCount; i++) {
        if (strncmp(texts[i], text, GPS_TEXT_LEN - 1) == 0) {
            return;
        }
    }
    taskENTER_CRITICAL();
    if (textCount == GPS_MAX_TEXTS) {
        memmove(texts[0], texts[1], sizeof(texts[0]) * (GPS_MAX_TEXTS - 1));
        textCount--;
    }
    strncpy(texts[textCount], text, GPS_TEXT_LEN - 1);
    texts[textCount][GPS_TEXT_LEN - 1] = '\0';
    textCount++;
    taskEXIT_CRITICAL();
}

/* ddmm.mmmm / dddmm.mmmm plus N/S/E/W to signed degrees. Truncating is
   floor() here (NMEA gives the sign as a letter), and avoids libm. */
static float nmea_to_decimal_degrees(const char *field, char dir) {
    double const raw = strtod(field, NULL);
    double const degreesWhole = (double)(long)(raw / 100.0);
    double const minutes = raw - degreesWhole * 100.0;
    double decimal = degreesWhole + minutes / 60.0;
    if (dir == 'S' || dir == 'W') {
        decimal = -decimal;
    }
    return (float)decimal;
}

/* XOR of everything between '$' and '*'. A bad or torn line is dropped. */
static bool nmea_checksum_valid(const char *sentence) {
    const char *p = sentence + 1; /* skip leading '$' */
    uint8_t checksum = 0;
    while (*p != '\0' && *p != '*') {
        checksum ^= (uint8_t)*p;
        p++;
    }
    if (*p != '*') {
        return false; /* no checksum present -- torn line */
    }
    p++;
    uint8_t const expected = (uint8_t)strtoul(p, NULL, 16);
    return checksum == expected;
}

/* Splits in place on ',' and '*'. Not strtok(), which merges ",," and
   would shift every field after an empty one. Returns the field count. */
static uint8_t split_fields(char *sentence, char *fields[], uint8_t maxFields) {
    uint8_t count = 0;
    char *p = sentence;
    fields[count++] = p;
    while (*p != '\0' && count < maxFields) {
        if (*p == ',' || *p == '*') {
            *p = '\0';
            fields[count++] = p + 1;
        }
        p++;
    }
    return count;
}

/* GGA: 0 $xxGGA, 1 time, 2 lat, 3 N/S, 4 lon, 5 E/W, 6 fix quality,
   7 satellites, 8 HDOP, 9 altitude. Decides the status: quality 0 or an
   empty position is FAILED. */
static void parse_gga(char *fields[]) {
    /* Before the fix check: "3 satellites, no fix yet" is worth seeing. */
    latestFix.satellites = (uint8_t)strtoul(fields[7], NULL, 10);
    latestFix.alive = true;
    lastGgaTick = xTaskGetTickCount();

    uint32_t const fixQuality = strtoul(fields[6], NULL, 10);
    if (fixQuality == 0 || fields[2][0] == '\0' || fields[4][0] == '\0') {
        latestFix.status = SENSOR_STATUS_FAILED;
        return;
    }

    latestFix.latitude_deg = nmea_to_decimal_degrees(fields[2], fields[3][0]);
    latestFix.longitude_deg = nmea_to_decimal_degrees(fields[4], fields[5][0]);
    latestFix.altitude_m = (float)strtod(fields[9], NULL);
    latestFix.status = SENSOR_STATUS_OK;
}

/* RMC: 2 status (A valid, V void), 7 speed in knots. Only adds speed;
   GGA alone decides whether there is a fix. A void RMC leaves the speed
   as it was. */
static void parse_rmc(char *fields[]) {
    if (fields[2][0] != 'A') {
        return;
    }
    double const speedKnots = strtod(fields[7], NULL);
    latestFix.speed_mps = (float)(speedKnots * 0.514444); /* 1 knot = 0.514444 m/s */
}

static void gps_process_sentence(char *sentence) {
    if (!nmea_checksum_valid(sentence)) {
        return;
    }
    validSentenceCount++;

    char *fields[GPS_MAX_FIELDS];
    uint8_t const fieldCount = split_fields(sentence, fields, GPS_MAX_FIELDS);

    /* Match the sentence type, whatever the talker ID ($GP, $GN, $GL...). */
    size_t const idLen = strlen(fields[0]);
    if (idLen < 3) {
        return;
    }
    char const *type = fields[0] + idLen - 3;
    count_sentence(fields[0] + 1); /* without the '$' */

    if (strcmp(type, "GGA") == 0 && fieldCount >= 10) {
        parse_gga(fields);
    } else if (strcmp(type, "RMC") == 0 && fieldCount >= 9) {
        parse_rmc(fields);
    } else if (strcmp(type, "TXT") == 0 && fieldCount >= 5) {
        keep_text(fields[4]);
    }
    /* Other sentences only count as valid. */
}

/* Collects one byte, handing a complete line to gps_process_sentence().
   '$' always starts a new line, so a lost byte or starting mid-sentence
   costs one sentence and needs no resync logic. */
static void gps_process_byte(uint8_t b) {
    bytesReceivedCount++;

    if (b == '$') {
        lineLen = 0;
        lineBuf[lineLen++] = (char)b;
        return;
    }

    if (lineLen == 0) {
        return; /* mid-stream, before the first '$' this boot (or after a drop) */
    }

    if (b == '\r' || b == '\n') {
        lineBuf[lineLen] = '\0';
        gps_process_sentence(lineBuf);
        lineLen = 0;
        return;
    }

    if (lineLen < GPS_LINE_MAX_LEN - 1) {
        lineBuf[lineLen++] = (char)b;
    } else {
        /* Overlong line -- drop it, resync on the next '$' rather than
           parsing a truncated/misaligned sentence. */
        lineLen = 0;
    }
}

/* Whether a UART was bound this boot. Set once; changing gps.port or
   gps.source needs a reboot. */
static bool gps_uart_bound;

static void gps_task(void *arg) {
    (void)arg;

    GpsFix fallback = {0};
    fallback.status = SENSOR_STATUS_FAILED;
    SupervisorHandle handle = supervisor_register("gps", gps_queue, &fallback, sizeof(fallback),
                                                    pdMS_TO_TICKS(GPS_TASK_PERIOD_MS * 3));

#if HELM_FEATURE_PARAMS_PERSIST
    /* Bind only `source = direct` with NMEA. Anything else (none,
       onboard, a bridge, another protocol) leaves the GPS unbound and
       FAILED. */
    uint32_t source = PARAM_PORT_SOURCE_NONE;
    uint32_t port = PARAM_PORT_UNSET;
    uint32_t protocol = GPS_PROTOCOL_NMEA;
    param_get_u32(PARAM_GPS_SOURCE, &source);
    param_get_u32(PARAM_GPS_PORT, &port);
    param_get_u32(PARAM_GPS_PROTOCOL, &protocol);

    if (source == PARAM_PORT_SOURCE_DIRECT && protocol == GPS_PROTOCOL_NMEA) {
        /* False for a port this board can't bind GPS to (matek_h743: B or C). */
        gps_uart_bound = board_gps_uart_init((uint8_t)port);
    }
#endif
    /* Without a settings store nothing is bound (no such board has a GPS UART). */

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(GPS_TASK_PERIOD_MS));

        if (gps_uart_bound) {
            while (board_gps_uart_available()) {
                gps_process_byte(board_gps_uart_read_byte());
            }
        }

        if (latestFix.alive && xTaskGetTickCount() - lastGgaTick > pdMS_TO_TICKS(GPS_SILENT_MS)) {
            latestFix.alive = false;
            latestFix.status = SENSOR_STATUS_FAILED;
        }

        xQueueOverwrite(gps_queue, &latestFix);
        supervisor_kick(handle);
    }
}

void gps_start(void) {
    gps_queue = xQueueCreate(1, sizeof(GpsFix));

    latestFix.status = SENSOR_STATUS_FAILED;
    xQueueOverwrite(gps_queue, &latestFix);

    /* Four times the minimum stack: NMEA parsing uses strtod(). */
    xTaskCreate(gps_task, "gps", configMINIMAL_STACK_SIZE * 4, NULL, TASK_PRIO_SENSORS, NULL);
}

void gps_get_latest(GpsFix *out) {
    xQueuePeek(gps_queue, out, 0);
}

void gps_get_counters(uint32_t *bytesReceived, uint32_t *validSentences, uint32_t *bytesDropped) {
    *bytesDropped = board_gps_uart_dropped();
    *bytesReceived = bytesReceivedCount;
    *validSentences = validSentenceCount;
}

uint8_t gps_get_sentence_counts(GpsSentenceCount *out, uint8_t max, uint32_t *other, uint32_t *sinceMs) {
    taskENTER_CRITICAL();
    uint8_t const n = sentenceIdCount < max ? sentenceIdCount : max;
    memcpy(out, sentenceCounts, n * sizeof(out[0]));
    *other = otherSentenceCount;
    *sinceMs = firstSentenceTick * portTICK_PERIOD_MS;
    taskEXIT_CRITICAL();
    return n;
}

uint8_t gps_get_texts(char out[][GPS_TEXT_LEN], uint8_t max) {
    taskENTER_CRITICAL();
    uint8_t const n = textCount < max ? textCount : max;
    memcpy(out, texts, n * sizeof(texts[0]));
    taskEXIT_CRITICAL();
    return n;
}

#endif /* HELM_HAS_GPS_UART_TRANSPORT */
