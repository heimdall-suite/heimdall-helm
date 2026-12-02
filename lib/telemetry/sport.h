#ifndef HELM_TELEMETRY_SPORT_H
#define HELM_TELEMETRY_SPORT_H

#include <stdint.h>

/* S.Port adapter (#18): answers Helm's polls on the receiver's one-wire
   bus from telemetry.h's table, and takes trim pushes from a Lua script's
   sportTelemetryPush() (#42; Betaflight's receive state machine). The CLI's
   `param set` does the same as a push. Transport: board.h (UART7/PE8 on
   matek_h743). Empty without HELM_HAS_SPORT_UART; started only when
   HELM_FEATURE_TELEMETRY_SPORT is also set (src/main.c). */
void sport_start(void);

/* For `diag sport`: polls seen and polls for Helm. Neither growing: no
   polling. Only the first: Helm's ID never asked. Both: working. */
void sport_get_counters(uint32_t *pollMarkers, uint32_t *pollMatches);

/* Trim pushes applied and rejected (#42, #65). The only place a rejection
   shows: nothing replies to the radio yet. */
void sport_get_push_counters(uint32_t *applied, uint32_t *rejected);

#endif /* HELM_TELEMETRY_SPORT_H */
