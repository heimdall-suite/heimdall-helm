#ifndef HELM_BLACKBOX_H
#define HELM_BLACKBOX_H

/* The blackbox (#43): logs every raw IMU sample and the state at every
   servo frame, in the hbb format (hbb.h), to the board's log storage
   (log_storage.h). Turned on and off by the Log function (log.record.ch, lib/mapping), or
   from the CLI. Never holds up the IMU or the flight chain: the IMU task
   only copies its samples into a buffer, and the servo stage only wakes
   this module's task. If the buffer fills, records are dropped, counted,
   and the count is logged. */

#include <stdbool.h>
#include <stdint.h>

#include "log_storage.h"

void blackbox_start(void);

/* `log start | stop | status`. start/stop wait up to a second for the
   task to act. */
void blackbox_command(char const *args, LogStoragePrint print);

bool blackbox_logging(void);

#endif /* HELM_BLACKBOX_H */
