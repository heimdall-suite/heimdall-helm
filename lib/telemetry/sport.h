#ifndef HELM_TELEMETRY_SPORT_H
#define HELM_TELEMETRY_SPORT_H

#include <stdint.h>

/* S.Port adapter (#18): answers Helm's polls on the receiver's one-wire
   bus from telemetry.h's table, and carries the radio config protocol
   (#76): requests from a Lua script's sportTelemetryPush() (Betaflight's
   receive state machine), replies in place of a telemetry value.
   Transport: board.h (UART7/PE8 on
   matek_h743). Empty without HELM_HAS_SPORT_UART; started only when
   HELM_FEATURE_TELEMETRY_SPORT is also set (src/main.c). */
void sport_start(void);

/* For `diag sport`: polls seen and polls for Helm. Neither growing: no
   polling. Only the first: Helm's ID never asked. Both: working. */
void sport_get_counters(uint32_t *pollMarkers, uint32_t *pollMatches);

/* Radio config chunks (#76): requests queued for the radio config task,
   and reply chunks sent. In growing, out not: the task isn't answering. */
void sport_get_cfg_counters(uint32_t *chunksIn, uint32_t *chunksOut);

#endif /* HELM_TELEMETRY_SPORT_H */
