#ifndef HELM_OUTPUT_H
#define HELM_OUTPUT_H

#include <stdbool.h>
#include <stdint.h>
#include "board_features.h"
#include "rx.h"

/* Output stage: turns channels and function values into one pulse per
   physical output. Per output it owns:
   - the source (`out<N>.src`, #72): off, a receiver channel, or a function
   - failsafe (#66): hold, no pulses, or a set value (`out<N>.fs`) when the
     source has no valid value. The receiver's own failsafe values are
     never used.
   - for function outputs: min/center/max trim and reverse (#37, #39).
     Channel outputs are pure passthrough; trim and reverse belong in the
     transmitter.
   servos[] is sized to the board's outputs (HELM_SERVO_COUNT), not to the
   receiver's channels. */
typedef struct {
    uint16_t servos[HELM_SERVO_COUNT];
    RxStatus status;
} OutputFrame;

void output_start(void);
void output_get_latest(OutputFrame *out);

/* One output, described for clients labelling out<N>.* (`cfg info`, #69).
   Shows the routing this boot runs with: `out<N>.src` takes effect after a
   reboot. */
typedef struct {
    const char *label;    /* silkscreen label, e.g. "S3" / "OUT1" */
    bool isPassthrough;   /* true: raw RX channel, trim/reverse don't apply */
    uint8_t channelIndex; /* 0-based RX channel, passthrough only */
    const char *function; /* "pitch", or "off" (no pulses), when !isPassthrough; else NULL */
} OutputSlotInfo;

/* False if slot >= HELM_SERVO_COUNT. Valid after output_start(). */
bool output_slot_info(uint8_t slot, OutputSlotInfo *out);

#endif /* HELM_OUTPUT_H */
