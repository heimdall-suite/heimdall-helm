#ifndef HELM_CONTROL_H
#define HELM_CONTROL_H

#include <stdbool.h>
#include <stdint.h>
#include "board_features.h"
#include "rx.h"

/* Control stage (#35). No control law yet (#50): Pitch passes its target
   through, in every mode. `pitchActive` is false when Pitch has no valid
   input, and then the output's own failsafe applies; `pitchOutput` only
   means something when it's true. `channels[]` is the raw channels, as
   mapping passes them. */
typedef struct {
    bool pitchActive;
    uint16_t pitchOutput;
#if HELM_FEATURE_TEST_FUNCTION
    /* Bench-only (#79): Pitch's input, offset and delayed by a known
       amount -- see control.c's test_function_step(). */
    bool testActive;
    uint16_t testOutput;
#endif
    uint16_t channels[RX_MAX_CHANNELS];
    RxStatus status;
} ControlFrame;

void control_start(void);
void control_get_latest(ControlFrame *out);

#endif /* HELM_CONTROL_H */
