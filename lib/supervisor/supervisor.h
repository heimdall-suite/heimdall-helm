#ifndef HELM_SUPERVISOR_H
#define HELM_SUPERVISOR_H

#include <stddef.h>
#include <stdint.h>
#include "board_features.h"
#include "FreeRTOS.h"
#include "queue.h"

/* Module supervisor (.docs/architecture/module-architecture.md, "Fault
   isolation"). A module publishes into its own length-1 queue, registers
   that queue with a safe fallback value and a longest period, and calls
   supervisor_kick() on every pass, new data or not. A module that hasn't
   kicked in time gets its fallback written into its own queue, so
   everything downstream sees the same thing as when a source fails on its
   own (e.g. RX losing its link).

   This catches a task that stopped running. A driver's own timeout (e.g.
   lib/rx/shared/rx_timeout.c) catches a source that stopped sending; both
   can set the same failsafe status. */

/* Largest fallback value. Fixed-size tables, no heap: this must still
   work when the heap is what a module wedged on. */
#define SUPERVISOR_MAX_VALUE_BYTES 64

/* Per board, board_features.h. */
#define SUPERVISOR_MAX_MODULES HELM_SUPERVISOR_MAX_MODULES

typedef int SupervisorHandle;
#define SUPERVISOR_INVALID_HANDLE (-1)

/* Registers a module.
   - `output_queue`: its length-1 latest-value queue, already created.
   - `fallback_value`/`fallback_size`: copied now, so a stack local is fine.
     The size must equal the queue's item size (the supervisor can't check)
     and fit SUPERVISOR_MAX_VALUE_BYTES.
   - `max_period_ticks`: how long it may go without a kick.
   A full table or an oversized fallback stops in Error_Handler(): an
   unsupervised module must never pass silently (#80). */
SupervisorHandle supervisor_register(const char *name, QueueHandle_t output_queue,
                                      const void *fallback_value, size_t fallback_size,
                                      TickType_t max_period_ticks);

/* Call on every pass of the module's task. No-op on an invalid handle. */
void supervisor_kick(SupervisorHandle handle);

/* Marks a registered module as one whose wedge must reset the MCU (#80):
   while it is past its period, the supervisor stops feeding the IWDG.
   For a module at the end of the chain, whose fallback value nothing
   reads -- servo, which would otherwise leave every output frozen at its
   last pulse. No effect on boards without HELM_HAS_IWDG. */
void supervisor_set_reset_on_wedge(SupervisorHandle handle);

/* Starts the supervisor task, from main() before any module registers.
   On boards with HELM_HAS_IWDG it also starts the watchdog and feeds it
   after each complete sweep (#5). */
void supervisor_start(void);

#endif /* HELM_SUPERVISOR_H */
