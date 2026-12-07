#ifndef HELM_CRSF_TELEMETRY_H
#define HELM_CRSF_TELEMETRY_H

#include <stddef.h>
#include <stdint.h>

/* CRSF telemetry (#19): frames to the receiver, which ExpressLRS carries
   to the radio. Reads only the telemetry table (telemetry.h). */

/* Starts the sending task (HELM_FEATURE_TELEMETRY_CRSF and
   HELM_HAS_CRSF_TX). Sends nothing unless CRSF is the receiver this
   boot. */
void crsf_telemetry_start(void);

/* Radio config reply chunks (#76) sent as frame 0x7B. Requests in
   (rx_crsf_cfg_chunks_in()) growing but not this: the radio config task
   isn't answering; both growing but the radio hears nothing: the
   downlink. */
uint32_t crsf_telemetry_cfg_chunks_out(void);

/* Pitch mode and target as the flight mode text: "OFF 45%", "LIMIT 7.0",
   "ACTIVE 7.0". The values are TELEM_FIELD_PITCH_MODE and _TARGET.
   Writes at most `size` bytes including the terminating zero; returns
   the length without it. */
size_t crsf_telemetry_mode_text(float mode, float target, char *out, size_t size);

/* CRSF battery frame payload (0x08): voltage and current in tenths,
   big-endian, then capacity used (3 bytes) and remaining percent, both 0:
   Helm doesn't count either. Negative values send 0. */
#define CRSF_BATTERY_PAYLOAD_LEN 8U
void crsf_telemetry_battery_payload(float volts, float amps, unsigned char out[CRSF_BATTERY_PAYLOAD_LEN]);

/* CRSF attitude frame payload (0x1E): pitch, roll and yaw as signed
   radians x 10000, big-endian, as Betaflight sends them. Yaw is 0: no
   heading yet (#48). EdgeTX shows Ptch and Roll. */
#define CRSF_ATTITUDE_PAYLOAD_LEN 6U
void crsf_telemetry_attitude_payload(float pitch_deg, float roll_deg, unsigned char out[CRSF_ATTITUDE_PAYLOAD_LEN]);

#endif /* HELM_CRSF_TELEMETRY_H */
