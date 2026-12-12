#ifndef HELM_LOG_STORAGE_H
#define HELM_LOG_STORAGE_H

/* The board's log storage (#127) for the rest of the firmware: the log
   store (flashlog.h) behind a mutex, mounted on first use, and its CLI
   commands. The capture task (#43) will write through the same lock. */

#include <stdbool.h>

typedef void (*LogStoragePrint)(char const *text);

/* Creates the lock. From main(), before the scheduler. */
void log_storage_start(void);

/* Held around every flashlog_*() call. lock() mounts the chip the first
   time; false if it isn't there (the lock is then not held). */
bool log_storage_lock(void);
void log_storage_unlock(void);

/* `log list | erase | test <kB> | verify <n>`. Blocks the caller while it
   runs: an erase or a long test takes seconds. */
void log_storage_command(char const *args, LogStoragePrint print);

/* `diag flash`: the chip, its bad blocks, the logs and the room left. */
void log_storage_diag(LogStoragePrint print);

#endif /* HELM_LOG_STORAGE_H */
