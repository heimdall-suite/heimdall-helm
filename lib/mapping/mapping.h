#ifndef HELM_MAPPING_H
#define HELM_MAPPING_H

#include <stdbool.h>
#include <stdint.h>
#include "rx.h"

/* Mapping stage (#34): gives channels a meaning. One function so far,
   Pitch, with a mode and a target input read from the channels its
   settings name (`pitch.mode.ch`, `pitch.target.ch`, #72). `channels[]`
   still carries every raw channel; output routing decides what passes
   through.

   Pitch's failsafe is decided here (mode OFF, target center, pitchValid
   false); a passthrough channel's is decided per output in the output
   stage (#66). .docs/architecture/receiver-to-servo.md, "Failsafe". */
typedef enum {
    PITCH_MODE_OFF,
    PITCH_MODE_LIMIT,
    PITCH_MODE_ACTIVE,
} PitchMode;

typedef struct {
    uint16_t channels[RX_MAX_CHANNELS]; /* raw passthrough, every channel */
    PitchMode pitchMode;                /* from pitch.mode.ch, forced OFF on failsafe */
    uint16_t pitchTarget;               /* from pitch.target.ch, forced to a safe centered
                                            setpoint on failsafe */
    RxStatus status;
    bool pitchValid;    /* false: Pitch's output goes to its slot's failsafe */
} MappingFrame;

void mapping_start(void);
void mapping_get_latest(MappingFrame *out);

#endif /* HELM_MAPPING_H */
