/* The log store behind a lock, and its CLI commands (#127). See
   log_storage.h. */
#include "board_features.h"
#if HELM_HAS_SPI_NAND

#include "log_storage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "flashlog.h"
#include "semphr.h"
#include "task.h"

static SemaphoreHandle_t lock;
static bool mounted;
static uint32_t mountMs;

void log_storage_start(void) {
    lock = xSemaphoreCreateMutex();
}

bool log_storage_lock(void) {
    xSemaphoreTake(lock, portMAX_DELAY);
    if (!mounted) {
        TickType_t const start = xTaskGetTickCount();
        mounted = flashlog_mount() == FLASHLOG_OK;
        mountMs = (uint32_t)((xTaskGetTickCount() - start) * portTICK_PERIOD_MS);
    }
    if (!mounted) {
        xSemaphoreGive(lock);
    }
    return mounted;
}

void log_storage_unlock(void) {
    xSemaphoreGive(lock);
}

/* CRC-32 as zlib's, a byte at a time from a table: bit by bit it cost a
   quarter of a download's time. The table is built on first use. */
static uint32_t crc32_update(uint32_t crc, uint8_t const *p, uint32_t n) {
    static uint32_t table[256];
    if (table[1] == 0U) {
        for (uint32_t i = 0; i < 256U; i++) {
            uint32_t c = i;
            for (int b = 0; b < 8; b++) {
                c = (c >> 1) ^ (0xEDB88320U & (0U - (c & 1U)));
            }
            table[i] = c;
        }
    }
    crc = ~crc;
    for (uint32_t i = 0; i < n; i++) {
        crc = (crc >> 8) ^ table[(crc ^ p[i]) & 0xFFU];
    }
    return ~crc;
}

/* ---- Download ---- */

LogReadResult log_storage_read(uint8_t index, uint32_t offset, uint32_t len, LogReadSink const *sink, void *ctx) {
    if (!log_storage_lock()) {
        return LOG_READ_NO_CHIP;
    }
    FlashLogInfo info;
    LogReadResult result = LOG_READ_OK;
    if (flashlog_writing()) {
        result = LOG_READ_BUSY;
    } else if (!flashlog_info(index, &info)) {
        result = LOG_READ_NO_LOG;
    }
    if (result != LOG_READ_OK) {
        log_storage_unlock();
        return result;
    }
    len = offset >= info.bytes ? 0U : (len > info.bytes - offset ? info.bytes - offset : len);
    sink->begin(ctx, offset, len);
    static uint8_t page[2048];
    uint32_t crc = 0U;
    uint32_t done = 0U;
    while (done < len) {
        uint32_t const want = len - done < sizeof(page) ? len - done : (uint32_t)sizeof(page);
        uint32_t got = 0U;
        if (result == LOG_READ_OK &&
            (flashlog_read(index, offset + done, page, want, &got) != FLASHLOG_OK || got == 0U)) {
            result = LOG_READ_BAD_PAGE;
        }
        if (result != LOG_READ_OK) {
            memset(page, 0, want);
            got = want;
        }
        crc = crc32_update(crc, page, got);
        sink->data(ctx, page, got);
        done += got;
    }
    sink->end(ctx, crc, result);
    log_storage_unlock();
    return result;
}

/* ---- The CLI ---- */

static char line[112];
static uint8_t buf[256];

/* `log test`'s data: byte `offset` of log `id`, a hash, so a page read
   from the wrong place doesn't match by chance. */
static uint8_t pattern(uint32_t id, uint32_t offset) {
    uint32_t x = (offset ^ (id << 24)) * 0x9E3779B1U;
    return (uint8_t)(x >> 24);
}

static uint32_t payload_bytes(void) {
    return (uint32_t)flashlog_geometry()->pageSize - FLASHLOG_HEADER_BYTES;
}

static void print_no_chip(LogStoragePrint print) {
    snprintf(line, sizeof(line), "flash: no chip (jedec=%06lX)\r\n", (unsigned long)flashlog_geometry()->jedecId);
    print(line);
}

static void cmd_list(LogStoragePrint print) {
    uint8_t const n = flashlog_count();
    for (uint8_t i = 0; i < n; i++) {
        FlashLogInfo info;
        flashlog_info(i, &info);
        snprintf(line, sizeof(line), "  %u: id=%lu bytes=%lu block=%lu %s\r\n", (unsigned)i, (unsigned long)info.id,
                 (unsigned long)info.bytes, (unsigned long)info.firstBlock,
                 flashlog_writing() && i == n - 1U ? "writing" : (info.closed ? "closed" : "cut off"));
        print(line);
    }
    FlashLogStats s;
    flashlog_stats(&s);
    snprintf(line, sizeof(line), "%u logs, %lu kB free\r\n", (unsigned)n, (unsigned long)(s.freeBytes / 1024U));
    print(line);
}

/* Reads log `index` and compares it with `log test`'s data. */
static void verify(uint8_t index, LogStoragePrint print) {
    FlashLogInfo info;
    if (!flashlog_info(index, &info)) {
        print("log verify: no such log\r\n");
        return;
    }
    TickType_t const start = xTaskGetTickCount();
    uint32_t const payload = payload_bytes();
    uint32_t offset = 0U;
    uint32_t wrong = 0U;
    uint32_t badPages = 0U;
    while (offset < info.bytes) {
        uint32_t got = 0U;
        FlashLogResult const r = flashlog_read(index, offset, buf, sizeof(buf), &got);
        if (r == FLASHLOG_BAD_PAGE) {
            badPages++;
            offset = (offset / payload + 1U) * payload; /* the next page */
            continue;
        }
        if (r != FLASHLOG_OK || got == 0U) {
            break;
        }
        for (uint32_t i = 0; i < got; i++) {
            wrong += buf[i] != pattern(info.id, offset + i) ? 1U : 0U;
        }
        offset += got;
    }
    uint32_t const ms = (uint32_t)((xTaskGetTickCount() - start) * portTICK_PERIOD_MS);
    snprintf(line, sizeof(line), "log verify: id=%lu bytes=%lu read=%lu wrong=%lu bad_pages=%lu ms=%lu -> %s\r\n",
             (unsigned long)info.id, (unsigned long)info.bytes, (unsigned long)offset, (unsigned long)wrong,
             (unsigned long)badPages, (unsigned long)ms,
             wrong == 0U && badPages == 0U && offset >= info.bytes ? "OK" : "FAILED");
    print(line);
}

/* Writes `kB` of `log test`'s data as a new log, timed, then verifies it.
   Pulling the power part-way is the power-loss test. */
static void cmd_test(uint32_t kB, LogStoragePrint print) {
    uint32_t id = 0U;
    FlashLogResult r = flashlog_begin(&id);
    if (r != FLASHLOG_OK) {
        snprintf(line, sizeof(line), "log test: %s\r\n", flashlog_result_name(r));
        print(line);
        return;
    }
    uint32_t const total = kB * 1024U;
    TickType_t const start = xTaskGetTickCount();
    uint32_t done = 0U;
    while (done < total && r == FLASHLOG_OK) {
        uint32_t const n = total - done < sizeof(buf) ? total - done : (uint32_t)sizeof(buf);
        for (uint32_t i = 0; i < n; i++) {
            buf[i] = pattern(id, done + i);
        }
        r = flashlog_append(buf, n);
        done += n;
        if (done % (1024U * 1024U) == 0U) {
            snprintf(line, sizeof(line), "  %lu MB\r\n", (unsigned long)(done / (1024U * 1024U)));
            print(line);
        }
    }
    FlashLogResult const e = flashlog_end();
    uint32_t const ms = (uint32_t)((xTaskGetTickCount() - start) * portTICK_PERIOD_MS);
    uint32_t const pages = (total + payload_bytes() - 1U) / payload_bytes();
    snprintf(line, sizeof(line), "log test: id=%lu bytes=%lu ms=%lu kB/s=%lu us/page=%lu -> %s\r\n",
             (unsigned long)id, (unsigned long)total, (unsigned long)ms,
             (unsigned long)(ms ? (uint64_t)total * 1000U / 1024U / ms : 0U),
             (unsigned long)(pages ? (uint64_t)ms * 1000U / pages : 0U),
             flashlog_result_name(r != FLASHLOG_OK ? r : e));
    print(line);
    verify((uint8_t)(flashlog_count() - 1U), print);
}

/* `log read`: log_storage_read() framed for the CLI, at most READ_MAX
   bytes a call:
     data <offset> <len>\r\n
     <len raw bytes>
     end <CRC-32 of the bytes, hex>\r\n     (or "end bad\r\n": ask again)
   tools/blackbox/download.py asks for a log piece by piece. */
#define READ_MAX 262144U

typedef struct {
    LogStoragePrint print;
    LogStorageWrite write;
} CliSink;

static void read_begin(void *ctx, uint32_t offset, uint32_t len) {
    snprintf(line, sizeof(line), "data %lu %lu\r\n", (unsigned long)offset, (unsigned long)len);
    ((CliSink *)ctx)->print(line);
}

static void read_data(void *ctx, uint8_t const *bytes, uint32_t len) {
    ((CliSink *)ctx)->write(bytes, len);
}

static void read_end(void *ctx, uint32_t crc, LogReadResult result) {
    if (result == LOG_READ_OK) {
        snprintf(line, sizeof(line), "end %08lX\r\n", (unsigned long)crc);
    } else {
        snprintf(line, sizeof(line), "end bad\r\n");
    }
    ((CliSink *)ctx)->print(line);
}

static void cmd_read(char const *args, LogStoragePrint print, LogStorageWrite write) {
    static LogReadSink const kSink = {read_begin, read_data, read_end};
    char *rest = NULL;
    long const n = strtol(args, &rest, 10);
    unsigned long const offset = strtoul(rest, &rest, 10);
    unsigned long const len = strtoul(rest, NULL, 10);
    CliSink cli = {print, write};
    LogReadResult const r = n < 0 || n > 255 ? LOG_READ_NO_LOG
                                             : log_storage_read((uint8_t)n, (uint32_t)offset,
                                                                len > READ_MAX ? READ_MAX : (uint32_t)len, &kSink, &cli);
    if (r == LOG_READ_NO_CHIP) {
        print_no_chip(print);
    } else if (r == LOG_READ_NO_LOG) {
        print("log read: no such log\r\n");
    } else if (r == LOG_READ_BUSY) {
        print("a log is being written: log stop first\r\n");
    }
}

void log_storage_command(char const *args, LogStoragePrint print, LogStorageWrite write) {
    bool const list = strcmp(args, "list") == 0;
    bool const erase = strcmp(args, "erase") == 0;
    bool const test = strncmp(args, "test ", 5) == 0;
    bool const check = strncmp(args, "verify ", 7) == 0;
    bool const read = strncmp(args, "read ", 5) == 0;
    if (!list && !erase && !test && !check && !read) {
        print("usage: log list | read <n> <offset> <len> | erase | test <kB> | verify <n>\r\n");
        return;
    }
    if (read) {
        cmd_read(args + 5, print, write); /* takes the lock itself */
        return;
    }
    if (!log_storage_lock()) {
        print_no_chip(print);
        return;
    }
    if (!list && flashlog_writing()) {
        print("a log is being written: log stop first\r\n");
    } else if (list) {
        cmd_list(print);
    } else if (erase) {
        print("erasing...\r\n");
        TickType_t const start = xTaskGetTickCount();
        FlashLogResult const r = flashlog_erase_all();
        snprintf(line, sizeof(line), "log erase: %s, ms=%lu\r\n", flashlog_result_name(r),
                 (unsigned long)((xTaskGetTickCount() - start) * portTICK_PERIOD_MS));
        print(line);
    } else if (test) {
        long const kB = strtol(args + 5, NULL, 10);
        if (kB <= 0 || kB > 262144) {
            print("usage: log test <kB>, 1-262144\r\n");
        } else {
            cmd_test((uint32_t)kB, print);
        }
    } else {
        long const n = strtol(args + 7, NULL, 10);
        verify(n >= 0 && n < 256 ? (uint8_t)n : 255U, print);
    }
    log_storage_unlock();
}

void log_storage_diag(LogStoragePrint print) {
    if (!log_storage_lock()) {
        print_no_chip(print);
        return;
    }
    NandGeometry const *g = flashlog_geometry();
    FlashLogStats s;
    flashlog_stats(&s);
    snprintf(line, sizeof(line), "flash: jedec=%06lX blocks=%lu pages/block=%u page=%u -> %lu MB\r\n",
             (unsigned long)g->jedecId, (unsigned long)g->blocks, (unsigned)g->pagesPerBlock, (unsigned)g->pageSize,
             (unsigned long)((uint64_t)g->blocks * g->pagesPerBlock * g->pageSize / (1024U * 1024U)));
    print(line);
    snprintf(line, sizeof(line), "flash: bad_blocks=%lu retired=%lu logs=%u free_kB=%lu dropped=%lu mount_ms=%lu\r\n",
             (unsigned long)s.badBlocks, (unsigned long)s.retiredBlocks, (unsigned)flashlog_count(),
             (unsigned long)(s.freeBytes / 1024U), (unsigned long)s.droppedBytes, (unsigned long)mountMs);
    print(line);
    log_storage_unlock();
}

#endif /* HELM_HAS_SPI_NAND */
