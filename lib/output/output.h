#ifndef HELM_OUTPUT_H
#define HELM_OUTPUT_H

#include <stdbool.h>
#include <stdint.h>
#include "board_features.h"
#include "rx.h"

/* Output mapping stage (issue #36) -- maps named signals (mapping.c's
   passthrough channels, or control.c's control-loop outputs) onto
   physical servo slots, per .docs/architecture/receiver-to-servo.md's
   "Output mapping" section. Real per-slot table lives in output.c
   (slotConfigs[], not exposed here) -- the servo driver, and anything
   else reading OutputFrame, only ever sees the final values, same
   "doesn't know or care where a value came from" discipline
   receiver-to-servo.md's "Servo driver" section already describes.

   Also owns, per slot (output.c's own comment for the full reasoning):
   - failsafe substitution: hold-last vs. a fixed configured preset,
     for a slot whose source (a passthrough channel, or a control loop)
     currently has no valid value -- moved here from mapping.c (#34) since
     this is the stage that actually knows which physical slot(s) a
     signal lands on.
   - direction/reverse: some physical servos are mounted such that a
     normal command drives them backwards from what's intended.
   - endpoint/subtrim trim (issue #37): a piecewise min/center/max
     scale from whatever range a slot's source produces (the known
     RX_CHANNEL_RAW_* convention for passthrough, optionally something
     else for a function) into this slot's own physical output range --
     same "output mapping owns physical-actuator facts, not the source"
     reasoning as failsafe/reverse above.

   HELM_SERVO_COUNT (board_features.h) sizes servos[] -- a real per-board
   hardware fact (how many physical servo connectors this board has),
   generally fewer than RX_MAX_CHANNELS, unlike every earlier stage in
   this chain which stayed sized to the RX channel count. servo.h's
   ServoFrame is sized the same way, for the same reason. */
typedef struct {
    uint16_t servos[HELM_SERVO_COUNT];
    RxStatus status;
} OutputFrame;

void output_start(void);
void output_get_latest(OutputFrame *out);

/* Issue #69 -- read-only description of one physical slot, for clients
   that need to label out<N>.* params (`cfg info`). slotConfigs[] itself
   stays private. Reports the routing this boot is running with (#72:
   `out<N>.src` is reboot-only, so a just-saved change shows up here
   after the reboot). */
typedef struct {
    const char *label;    /* silkscreen label, e.g. "S3" / "OUT1" */
    bool isPassthrough;   /* true: raw RX channel, trim/reverse don't apply */
    uint8_t channelIndex; /* 0-based RX channel, passthrough only */
    const char *function; /* "pitch", or "off" (no pulses), when !isPassthrough; else NULL */
} OutputSlotInfo;

/* False if slot >= HELM_SERVO_COUNT. Valid after output_start(). */
bool output_slot_info(uint8_t slot, OutputSlotInfo *out);

#endif /* HELM_OUTPUT_H */
