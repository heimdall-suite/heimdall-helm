#include "gps.h"

#include "board_features.h"

/* Empty on a board without a board_gps_uart_*() transport (board.h). */
#if HELM_HAS_GPS_UART_TRANSPORT

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "task_priorities.h"
#include "supervisor.h"
#include "board.h"
#include "ubx.h"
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

/* Two decimal digits at p, if both are digits and the value is in
   [lo, hi]. */
static bool two_digits(char const *p, uint8_t lo, uint8_t hi, uint8_t *out) {
    if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9') {
        return false;
    }
    uint8_t const v = (uint8_t)((p[0] - '0') * 10 + (p[1] - '0'));
    if (v < lo || v > hi) {
        return false;
    }
    *out = v;
    return true;
}

/* RMC: 1 UTC time hhmmss.ss, 2 status (A valid, V void), 7 speed in knots,
   8 course over ground in degrees true, 9 date ddmmyy. Adds speed, course
   and UTC; GGA alone decides whether there is a
   fix. A void RMC leaves the speed as it was and marks the time not
   valid. Out of line, keeping gps_task's frame under its limit. */
__attribute__((noinline)) static void parse_rmc(char *fields[]) {
    if (fields[2][0] != 'A') {
        latestFix.time_valid = false;
        return;
    }
    double const speedKnots = strtod(fields[7], NULL);
    latestFix.speed_mps = (float)(speedKnots * 0.514444); /* 1 knot = 0.514444 m/s */
    latestFix.course_deg = (float)strtod(fields[8], NULL);

    char const *t = fields[1];
    char const *d = fields[9];
    uint8_t hh, mi, ss, dd, mo, yy;
    bool const ok = strlen(t) >= 6 && strlen(d) == 6 && two_digits(t, 0, 23, &hh) && two_digits(t + 2, 0, 59, &mi) &&
                    two_digits(t + 4, 0, 60, &ss) && two_digits(d, 1, 31, &dd) && two_digits(d + 2, 1, 12, &mo) &&
                    two_digits(d + 4, 0, 99, &yy);
    if (ok) {
        latestFix.utc_hour = hh;
        latestFix.utc_min = mi;
        latestFix.utc_sec = ss;
        latestFix.utc_day = dd;
        latestFix.utc_month = mo;
        latestFix.utc_year = yy;
    }
    latestFix.time_valid = ok;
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
    } else if (strcmp(type, "RMC") == 0 && fieldCount >= 10) {
        parse_rmc(fields);
    } else if (strcmp(type, "TXT") == 0 && fieldCount >= 5) {
        keep_text(fields[4]);
    }
    /* Other sentences only count as valid. */
}

/* Collects one byte, handing a complete line to gps_process_sentence().
   '$' always starts a new line, so a lost byte or starting mid-sentence
   costs one sentence and needs no resync logic. */
/* ---- UBX replies, for gps_setup() ----
   The GPS task reads them out of the stream; the CLI task waits for them.
   Each reply bumps its sequence number after its data is written. */
static UbxParser ubxParser;
static volatile uint32_t ackSeq;
static uint8_t ackFor[2]; /* class and id the module answered */
static bool ackOk;        /* ACK, not NAK */
static volatile uint32_t verSeq;
#define GPS_VER_TEXT 128
static char verText[GPS_VER_TEXT];

/* MON-VER: swVersion[30], hwVersion[10], then 30-byte extension lines, all
   zero-padded. Kept as "hw | sw | ext; ext; ...". Out of line, with a
   static buffer: only the GPS task calls it, and its frame is small. */
__attribute__((noinline)) static void keep_version(uint8_t const *p, uint16_t len) {
    static char text[GPS_VER_TEXT];
    size_t n = 0;
    if (len >= 40U) {
        n = (size_t)snprintf(text, sizeof(text), "%.10s | %.30s", (char const *)p + 30, (char const *)p);
        for (uint16_t off = 40; off + 30U <= len && n < sizeof(text) - 1U; off = (uint16_t)(off + 30U)) {
            n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%.30s", off == 40 ? " | " : "; ",
                                  (char const *)p + off);
        }
    } else {
        text[0] = '\0';
    }
    taskENTER_CRITICAL();
    memcpy(verText, text, sizeof(verText));
    verText[sizeof(verText) - 1] = '\0';
    verSeq++;
    taskEXIT_CRITICAL();
}

static void handle_ubx(UbxParser const *p) {
    if (p->cls == UBX_CLASS_ACK && p->len == 2U) {
        taskENTER_CRITICAL();
        ackFor[0] = p->payload[0];
        ackFor[1] = p->payload[1];
        ackOk = p->id == UBX_ID_ACK_ACK;
        ackSeq++;
        taskEXIT_CRITICAL();
    } else if (p->cls == UBX_CLASS_MON && p->id == UBX_ID_MON_VER) {
        keep_version(p->payload, p->len);
    }
}

static void gps_process_byte(uint8_t b) {
    bytesReceivedCount++;

    /* UBX frames are binary and can hold any byte, '$' included: from B5
       to the frame's end, everything goes to the UBX parser. NMEA is
       ASCII, so B5 never starts or sits inside a sentence. */
    if (b == UBX_SYNC1 || ubx_parser_busy(&ubxParser)) {
        if (ubx_parser_feed(&ubxParser, b)) {
            handle_ubx(&ubxParser);
        }
        return;
    }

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

    /* Static: keeps gps_task's frame under its limit. */
    static GpsFix fallback;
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
            latestFix.time_valid = false;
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

/* ---- `gps setup` (u-blox M9/M10, CFG-VALSET) ---- */

/* What Helm reads (GGA, RMC) at 10 Hz, the rest off, and the sea motion
   model. Sea assumes no vertical speed and sea level, which steadies a
   boat's position and speed. */
static UbxKeyValue const kSetup[] = {
    {UBX_KEY_RATE_MEAS, 100U},
    {UBX_KEY_NAVSPG_DYNMODEL, UBX_DYNMODEL_SEA},
    {UBX_KEY_NMEA_GGA_UART1, 1U},
    {UBX_KEY_NMEA_RMC_UART1, 1U},
    {UBX_KEY_NMEA_GSV_UART1, 0U},
    {UBX_KEY_NMEA_GSA_UART1, 0U},
    {UBX_KEY_NMEA_GLL_UART1, 0U},
    {UBX_KEY_NMEA_VTG_UART1, 0U},
};

typedef enum { GPS_REPLY_NONE, GPS_REPLY_ACK, GPS_REPLY_NAK } GpsReply;

#define GPS_REPLY_WAIT_MS 1500U
#define GPS_REPLY_POLL_MS 20U

static bool wait_seq(volatile uint32_t const *seq, uint32_t before) {
    for (uint32_t waited = 0; waited < GPS_REPLY_WAIT_MS; waited += GPS_REPLY_POLL_MS) {
        if (*seq != before) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(GPS_REPLY_POLL_MS));
    }
    return *seq != before;
}

/* Sends a frame and waits for the module's ACK or NAK of it. */
static GpsReply send_and_wait_ack(uint8_t const *frame, uint16_t len) {
    uint32_t const before = ackSeq;
    if (!board_gps_uart_write(frame, len)) {
        return GPS_REPLY_NONE;
    }
    uint32_t seen = before;
    while (wait_seq(&ackSeq, seen)) {
        taskENTER_CRITICAL();
        bool const mine = ackFor[0] == frame[2] && ackFor[1] == frame[3];
        bool const ok = ackOk;
        seen = ackSeq;
        taskEXIT_CRITICAL();
        if (mine) {
            return ok ? GPS_REPLY_ACK : GPS_REPLY_NAK;
        }
    }
    return GPS_REPLY_NONE;
}

bool gps_setup(void (*print)(char const *line)) {
    if (!gps_uart_bound) {
        print("gps setup: no GPS port bound (gps.source, gps.port)\r\n");
        return false;
    }

    /* Static: only the CLI calls this, and they would crowd its frame. */
    static uint8_t frame[UBX_OVERHEAD + 4 + 16 * 8];
    uint32_t const verBefore = verSeq;
    uint16_t len = ubx_frame(UBX_CLASS_MON, UBX_ID_MON_VER, NULL, 0, frame, sizeof(frame));
    if (!board_gps_uart_write(frame, len) || !wait_seq(&verSeq, verBefore)) {
        print("gps setup: no answer to UBX MON-VER. A u-blox? Is its RX wired to the board's TX?\r\n");
        return false;
    }
    static char line[GPS_VER_TEXT + 24];
    taskENTER_CRITICAL();
    snprintf(line, sizeof(line), "gps setup: module %s\r\n", verText);
    taskEXIT_CRITICAL();
    print(line);

    /* Save as far as the module can: flash, else battery-backed RAM, else
       only until power-off. A layer the module lacks makes it NAK. */
    static uint8_t const kLayers[] = {UBX_LAYER_RAM | UBX_LAYER_BBR | UBX_LAYER_FLASH,
                                      UBX_LAYER_RAM | UBX_LAYER_BBR, UBX_LAYER_RAM};
    static char const *const kSaved[] = {"saved to flash", "saved to battery-backed RAM (no flash)",
                                         "NOT saved: until the module loses power"};
    for (size_t i = 0; i < sizeof(kLayers); i++) {
        len = ubx_valset(kLayers[i], kSetup, (uint8_t)(sizeof(kSetup) / sizeof(kSetup[0])), frame, sizeof(frame));
        GpsReply const reply = send_and_wait_ack(frame, len);
        if (reply == GPS_REPLY_ACK) {
            snprintf(line, sizeof(line),
                     "gps setup: ok, %s. GGA+RMC at 10 Hz, GSV/GSA/GLL/VTG off, sea model.\r\n", kSaved[i]);
            print(line);
            return true;
        }
        if (reply == GPS_REPLY_NONE) {
            print("gps setup: no ACK to CFG-VALSET (CFG-VALSET needs a u-blox M9 or newer)\r\n");
            return false;
        }
    }
    print("gps setup: the module refused the settings (NAK on every layer)\r\n");
    return false;
}

#endif /* HELM_HAS_GPS_UART_TRANSPORT */
