#ifndef HELM_DEBUG_HEARTBEAT_H
#define HELM_DEBUG_HEARTBEAT_H

/* Toggles the debug LED once a second (HELM_HAS_DEBUG_LED): the scheduler
   is alive. A task that does nothing on a board without one. */
void debug_heartbeat_start(void);

#endif /* HELM_DEBUG_HEARTBEAT_H */
