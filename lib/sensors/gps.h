#ifndef HELM_GPS_H
#define HELM_GPS_H

#include <stdbool.h>
#include <stdint.h>
#include "sensors.h"

/* GPS driver (#40, #56): NMEA 0183 over board_gps_uart_*() (board.h). A
   plug-in module that may be absent at boot or connected later, unlike
   the onboard sensors. Status stays FAILED while there is no fix, never
   an old fix marked OK.

   Built on boards with HELM_HAS_GPS_UART_TRANSPORT. Which port, if any,
   is gps.port/gps.protocol/gps.source (#54), read once at start; an
   unassigned port and an unplugged module look the same: FAILED. */
#define GPS_PROTOCOL_NMEA 0U /* the only one; UBX is #74. Any other value never binds. */

typedef struct {
    float latitude_deg;  /* decimal degrees, +N/-S -- only meaningful when status is OK */
    float longitude_deg; /* decimal degrees, +E/-W -- only meaningful when status is OK */
    float altitude_m;    /* MSL altitude, meters -- only meaningful when status is OK */
    float speed_mps;     /* ground speed, m/s -- only meaningful when status is OK, and
                             only ever set from a valid RMC sentence (see gps.c) */
    float course_deg;    /* course over ground, degrees true, 0-360 -- from a valid RMC,
                             as speed_mps; modules leave it empty (0) when standing still */
    uint8_t satellites;  /* as reported by GGA, also while there is no fix -- only
                             meaningful while alive is true */
    bool alive;          /* GGA is arriving; says nothing about whether there is a fix */
    /* UTC from RMC, while time_valid: from a valid RMC (status A), until a
       void one or the module goes silent. Two-digit year, as NMEA. */
    bool time_valid;
    uint8_t utc_year;  /* 0-99, 2000-2099 */
    uint8_t utc_month; /* 1-12 */
    uint8_t utc_day;   /* 1-31 */
    uint8_t utc_hour;
    uint8_t utc_min;
    uint8_t utc_sec;
    SensorStatus status; /* driven by GGA's own fix-quality field -- RMC only contributes
                             speed_mps on top, it never sets status itself (see gps.c) */
} GpsFix;

void gps_start(void);
void gps_get_latest(GpsFix *out);

/* For `diag gps`: bytes received (is the link alive at all), valid
   sentences (is it NMEA at this baud), and bytes lost to a full receive
   ring (#83). Tells "not talking" from "talking but no fix" on a bench
   without sky view. */
void gps_get_counters(uint32_t *bytesReceived, uint32_t *validSentences, uint32_t *bytesDropped);

/* For `diag gps`: valid sentences per full ID, talker and type ("GNGGA",
   "GPGSV"...), so the mix and update rate show. The first
   GPS_MAX_SENTENCE_IDS IDs seen are counted, in that order; later new IDs
   only add to `other`. `sinceMs` is the uptime of the first valid
   sentence. Returns the number of entries written. */
#define GPS_MAX_SENTENCE_IDS 16
typedef struct {
    char id[8];
    uint32_t count;
} GpsSentenceCount;
uint8_t gps_get_sentence_counts(GpsSentenceCount *out, uint8_t max, uint32_t *other, uint32_t *sinceMs);

/* The last GPS_MAX_TEXTS different $..TXT texts, oldest first. Modules
   name their make, hardware and firmware this way, mostly at power-on.
   Returns the number written; each is cut to GPS_TEXT_LEN - 1 chars. */
#define GPS_MAX_TEXTS 12 /* a u-blox power-on banner is about ten lines */
#define GPS_TEXT_LEN 48
uint8_t gps_get_texts(char out[][GPS_TEXT_LEN], uint8_t max);

/* `gps setup`: configures a u-blox M9/M10 over UBX CFG-VALSET: GGA and
   RMC at 10 Hz, every other NMEA sentence off, the sea motion model, and
   saves it in the module (flash, else battery-backed RAM). First asks the
   module what it is (MON-VER). Prints each step through `print`; blocks
   the caller up to a few seconds. Call from one task only (the CLI). */
bool gps_setup(void (*print)(char const *line));

#endif /* HELM_GPS_H */
