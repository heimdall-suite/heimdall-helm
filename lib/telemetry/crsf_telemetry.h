#ifndef HELM_CRSF_TELEMETRY_H
#define HELM_CRSF_TELEMETRY_H

#include <stddef.h>

/* CRSF telemetry (#19): frames to the receiver, which ExpressLRS carries
   to the radio. Reads only the telemetry table (telemetry.h). */

/* Starts the sending task (HELM_FEATURE_TELEMETRY_CRSF and
   HELM_HAS_CRSF_TX). Sends nothing unless CRSF is the receiver this
   boot. */
void crsf_telemetry_start(void);

/* Pitch mode and target as the flight mode text: "OFF 45%", "LIMIT 7.0",
   "ACTIVE 7.0". The values are TELEM_FIELD_PITCH_MODE and _TARGET.
   Writes at most `size` bytes including the terminating zero; returns
   the length without it. */
size_t crsf_telemetry_mode_text(float mode, float target, char *out, size_t size);

#endif /* HELM_CRSF_TELEMETRY_H */
