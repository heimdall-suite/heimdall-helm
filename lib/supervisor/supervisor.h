#ifndef HELM_SUPERVISOR_H
#define HELM_SUPERVISOR_H

#include <stddef.h>
#include <stdint.h>
#include "board_features.h"
#include "FreeRTOS.h"
#include "queue.h"

/* Generic module-liveness supervisor -- generalizes the OK/FAILSAFE
   status-substitution mechanism .docs/architecture/receiver-to-servo.md
   designs for RX to any module, per .docs/architecture/
   module-architecture.md's "Fault isolation" section.

   A module publishes its output as {value, status} into its own
   length-1 queue via xQueueOverwrite (see that doc's "Inter-stage data"
   section) and registers that queue here with a safe fallback value and
   an expected max update period. The module's own task then calls
   supervisor_kick() once per pass -- proving the TASK is still
   scheduling and running, independent of whether its DATA changed (a
   module with nothing new to report still kicks; only a task that's
   stopped executing entirely -- wedged, crashed, blocked forever --
   stops kicking). This is a different failure mode than a driver's own
   data-level timeout (e.g. lib/rx/shared/rx_timeout.c detecting "no
   valid frames arriving") -- both can independently drive the same
   OK/FAILSAFE status, for different reasons.

   If a registered module hasn't kicked within its declared period, the
   supervisor overwrites that module's OWN output queue with its
   registered fallback value -- the exact substitution a dead RX link
   already triggers via its own timeout, just supervisor-triggered here.
   Downstream consumers can't tell the difference, and don't need to. */

/* Cap on a module's {value,status} struct size the supervisor can hold
   as a fallback. Raise if a real module's output struct grows past
   this -- fixed-size by design, no dynamic allocation for the
   registration table (this table has to stay usable even under heap
   pressure that might be exactly the kind of thing a module wedges
   on). */
#define SUPERVISOR_MAX_VALUE_BYTES 64

/* Fixed upper bound on registered modules -- same fixed-size-table
   reasoning as SUPERVISOR_MAX_VALUE_BYTES. */
#define SUPERVISOR_MAX_MODULES HELM_SUPERVISOR_MAX_MODULES /* per board, board_features.h */

typedef int SupervisorHandle;
#define SUPERVISOR_INVALID_HANDLE (-1)

/* Registers a module with the supervisor.
   - `output_queue`: the module's own length-1 latest-value queue,
     already created by the caller via xQueueCreate(1, sizeof(...)).
   - `fallback_value`/`fallback_size`: a safe substitute value, copied by
     value now (not referenced later) -- safe to point at a stack local.
     `fallback_size` must exactly match `output_queue`'s configured item
     size (the supervisor has no way to query that itself) and must fit
     within SUPERVISOR_MAX_VALUE_BYTES.
   - `max_period_ticks`: how long the module has after this call (or its
     last supervisor_kick()) before it's treated as wedged.

   Returns a handle to pass to supervisor_kick(). A full table or a too
   large fallback_size is a configuration bug (raise the relevant cap
   above) and stops in Error_Handler(): an unsupervised module must never
   pass silently (#80). */
SupervisorHandle supervisor_register(const char *name, QueueHandle_t output_queue,
                                      const void *fallback_value, size_t fallback_size,
                                      TickType_t max_period_ticks);

/* Call once per pass from the registered module's own task, whether or
   not it produced fresh output this pass. A no-op on an invalid
   handle. */
void supervisor_kick(SupervisorHandle handle);

/* Marks a registered module as one whose wedge must reset the MCU (#80):
   while it is past its period, the supervisor stops feeding the IWDG.
   For a module at the end of the chain, whose fallback value nothing
   reads -- servo, which would otherwise leave every output frozen at its
   last pulse. No effect on boards without HELM_HAS_IWDG. */
void supervisor_set_reset_on_wedge(SupervisorHandle handle);

/* Starts the supervisor task. Call once from main(), after board_init()
   and before any module that will register with it -- unconditional,
   not gated behind a HELM_FEATURE_* flag, same as
   debug_heartbeat_start(): every board gets the safety net regardless of
   feature budget.

   On boards with HELM_HAS_IWDG set (issue #5,
   .docs/architecture/module-architecture.md's "Crash safety" section),
   this task also starts and feeds the independent hardware watchdog
   from its own healthy pass -- see supervisor.c. Boards without a
   ported IWDG driver still get the liveness/fallback-substitution
   mechanism above; they just don't get the reset-on-wedge backstop
   yet. */
void supervisor_start(void);

#endif /* HELM_SUPERVISOR_H */
