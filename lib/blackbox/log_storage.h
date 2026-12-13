#ifndef HELM_LOG_STORAGE_H
#define HELM_LOG_STORAGE_H

/* The board's log storage (#127) for the rest of the firmware: the log
   store (flashlog.h) behind a mutex, mounted on first use, and its CLI
   commands. The capture task (#43) will write through the same lock. */

#include <stdbool.h>
#include <stdint.h>

typedef void (*LogStoragePrint)(char const *text);
/* Raw bytes, zeros included: `log read`'s data. buf can be reused as
   soon as it returns. */
typedef void (*LogStorageWrite)(uint8_t const *buf, uint32_t len);

typedef enum {
    LOG_READ_OK,
    LOG_READ_NO_CHIP,
    LOG_READ_NO_LOG,
    LOG_READ_BUSY,     /* a log is being written: stop it first */
    LOG_READ_BAD_PAGE, /* a page read back wrong; ask again */
} LogReadResult;

/* Where log_storage_read() sends a piece. Each transport frames it its
   own way: the CLI's `log read` is one; a configurator protocol can be
   another. ctx is the caller's, passed through. */
typedef struct {
    /* First: len is the request, cut at the log's end (0 past it). */
    void (*begin)(void *ctx, uint32_t offset, uint32_t len);
    /* The bytes in order, a page or less at a time: len of them in all. */
    void (*data)(void *ctx, uint8_t const *buf, uint32_t len);
    /* Last: CRC-32 (zlib's) of the bytes sent, and how it went. */
    void (*end)(void *ctx, uint32_t crc, LogReadResult result);
} LogReadSink;

/* Creates the lock. From main(), before the scheduler. */
void log_storage_start(void);

/* Held around every flashlog_*() call. lock() mounts the chip the first
   time; false if it isn't there (the lock is then not held). */
bool log_storage_lock(void);
void log_storage_unlock(void);

/* Binary download (#43): up to len bytes of log `index` (0 = oldest) from
   offset, raw, to sink. Takes the lock itself and streams page by page,
   so a piece can be any size; the lock is held until end(), so keep
   pieces short enough not to stall the capture task. The sink is called
   only if the result before streaming is OK: otherwise only the return
   value says why. A page that reads back wrong mid-way still sends its
   bytes as zeros, so the count holds, and end() gets LOG_READ_BAD_PAGE. */
LogReadResult log_storage_read(uint8_t index, uint32_t offset, uint32_t len, LogReadSink const *sink, void *ctx);

/* `log list | read <n> <offset> <len> | erase | test <kB> | verify <n>`. Blocks the caller while it
   runs: an erase or a long test takes seconds. */
void log_storage_command(char const *args, LogStoragePrint print, LogStorageWrite write);

/* `diag flash`: the chip, its bad blocks, the logs and the room left. */
void log_storage_diag(LogStoragePrint print);

#endif /* HELM_LOG_STORAGE_H */
