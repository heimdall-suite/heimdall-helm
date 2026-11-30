#ifndef HELM_MAPPING_H
#define HELM_MAPPING_H

#include <stdbool.h>
#include <stdint.h>
#include "rx.h"

/* Function/input mapping stage (issue #34) -- assigns semantic meaning
   to raw RX channels via a table, rather than treating every channel as
   passthrough (issue #7's original stub). See .docs/architecture/
   receiver-to-servo.md's "Function/input mapping" section.

   One function so far, Pitch: a mode input and a target input, each read
   from the channel its param names (`pitch.mode.ch`/`pitch.target.ch`,
   #72 -- per vehicle, CH9/CH12 by default). `channels[]` below is still
   every raw channel unchanged (including the ones Pitch reads) -- output
   routing (`out<N>.src`) decides what, if anything, also passes them
   through; this stage doesn't hide them.

   Failsafe substitution for pitchMode/pitchTarget happens here (mode
   forces to Off, target forces to a safe centered setpoint) --
   deliberately NOT true for passthrough channels, where the receiver
   decides (#66). See receiver-to-servo.md's
   "Failsafe" section for why the split, not one stage owning all of it.

   Reuses RxStatus -- the same two-tier OK/FAILSAFE concept
   module-architecture.md generalizes to every module, not something
   RX-specific. */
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
    bool channelsValid; /* RxFrame.channels_valid */
    bool pitchValid;    /* false: Pitch's output goes to its slot's failsafe */
} MappingFrame;

void mapping_start(void);
void mapping_get_latest(MappingFrame *out);

#endif /* HELM_MAPPING_H */
