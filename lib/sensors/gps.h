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
    uint8_t satellites;  /* as reported by GGA, also while there is no fix -- only
                             meaningful while alive is true */
    bool alive;          /* GGA is arriving; says nothing about whether there is a fix */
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

#endif /* HELM_GPS_H */
