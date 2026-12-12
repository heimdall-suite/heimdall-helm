#ifndef HELM_SERVO_H
#define HELM_SERVO_H

#include <stdbool.h>
#include <stdint.h>
#include "board_features.h"
#include "rx.h"

/* PWM servo driver (#31). Timer output-compare PWM works the same on F1
   and H7; only the pins and timers per output differ (padConfigs[] in
   servo.c). It doesn't know where a value came from.

   The frame rate is one setting for every output: the period belongs to a
   timer, and outputs share timers. 50 Hz works with any servo. 250 and
   333 Hz suit some digital servos (bench: AGFRC B24CLM/B44DLM at 333 Hz,
   BMS-760MG at 250 Hz), but only if every servo on the board supports the
   rate; Helm can't check that.

   Values are 0/1/3: 2 is left unassigned on purpose (the owner's
   numbering). Read once at servo_start() from `servo.rate` (50 Hz without
   a settings store), so a change takes effect after a reboot. */
#define SERVO_RATE_50HZ 0U
#define SERVO_RATE_250HZ 1U
#define SERVO_RATE_333HZ 3U

/* servos[] in microseconds, written to the timer as they are (1 tick =
   1 us). One per output (HELM_SERVO_COUNT), laid out exactly like
   OutputFrame: servo.c copies one into the other. */
typedef struct {
    uint16_t servos[HELM_SERVO_COUNT];
    RxStatus status;
} ServoFrame;

void servo_start(void);
void servo_get_latest(ServoFrame *out);

/* Frame chain timing since these numbers were last reset (#78), for
   `diag frame`. */
typedef struct {
    uint32_t frames;   /* passes woken by the chain */
    uint32_t late;     /* of those, finished after the frame edge */
    uint32_t timeouts; /* passes nothing woke: the chain is broken */
    uint32_t max_us;   /* longest compare -> last register write */
    uint32_t lead_us;
    int32_t phase_us; /* second servo timer relative to the first */
} ServoFrameStats;

void servo_frame_stats(ServoFrameStats *out, bool reset);

/* The servo frame's period, us (servo_rate, read at start). */
uint32_t servo_frame_period_us(void);

/* One task to wake (a task notification) after every frame's pulses are
   written: the blackbox's state stream (#43). */
void servo_set_frame_listener(TaskHandle_t task);

#endif /* HELM_SERVO_H */
