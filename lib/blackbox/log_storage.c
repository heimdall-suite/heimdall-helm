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

/* `log read`: up to READ_MAX bytes of log n from offset, as
     data <offset> <len>
     <base64, 64 characters a line>
     end <CRC-32 of the bytes, hex>
   tools/blackbox/download.py asks for a log piece by piece. */
#define READ_MAX 16384U
#define READ_LINE_BYTES 48U

static uint32_t crc32_update(uint32_t crc, uint8_t const *p, uint32_t n) {
    crc = ~crc;
    for (uint32_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
    }
    return ~crc;
}

static void base64(uint8_t const *p, uint32_t n, char *text) {
    static char const kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint32_t o = 0U;
    for (uint32_t i = 0; i < n; i += 3U) {
        uint32_t const v = (uint32_t)p[i] << 16 | (i + 1U < n ? (uint32_t)p[i + 1U] << 8 : 0U) |
                           (i + 2U < n ? p[i + 2U] : 0U);
        text[o++] = kDigits[v >> 18];
        text[o++] = kDigits[(v >> 12) & 63U];
        text[o++] = i + 1U < n ? kDigits[(v >> 6) & 63U] : '=';
        text[o++] = i + 2U < n ? kDigits[v & 63U] : '=';
    }
    text[o++] = '\r';
    text[o++] = '\n';
    text[o] = '\0';
}

static void cmd_read(char const *args, LogStoragePrint print) {
    char *rest = NULL;
    long const n = strtol(args, &rest, 10);
    unsigned long const offset = strtoul(rest, &rest, 10);
    unsigned long len = strtoul(rest, NULL, 10);
    FlashLogInfo info;
    if (n < 0 || n > 255 || !flashlog_info((uint8_t)n, &info)) {
        print("log read: no such log\r\n");
        return;
    }
    len = len > READ_MAX ? READ_MAX : len;
    if (offset >= info.bytes) {
        len = 0U;
    } else if (len > info.bytes - offset) {
        len = info.bytes - offset;
    }
    snprintf(line, sizeof(line), "data %lu %lu\r\n", offset, len);
    print(line);
    /* Lines go out a batch at a time: USB sends full packets back to back
       within a frame, and each short one costs a frame (1 ms). */
    static char text[1024];
    size_t textLen = 0U;
    uint32_t crc = 0U;
    uint32_t done = 0U;
    while (done < len) {
        uint32_t const want = len - done < READ_LINE_BYTES ? (uint32_t)(len - done) : READ_LINE_BYTES;
        uint32_t have = 0U;
        while (have < want) {
            uint32_t got = 0U;
            if (flashlog_read((uint8_t)n, (uint32_t)offset + done + have, &buf[have], want - have, &got) !=
                    FLASHLOG_OK ||
                got == 0U) {
                print("log read: bad page\r\n");
                return;
            }
            have += got;
        }
        crc = crc32_update(crc, buf, have);
        base64(buf, have, &text[textLen]);
        textLen += strlen(&text[textLen]);
        done += have;
        if (textLen > sizeof(text) - 80U || done == len) {
            print(text);
            textLen = 0U;
        }
    }
    snprintf(line, sizeof(line), "end %08lX\r\n", (unsigned long)crc);
    print(line);
}

void log_storage_command(char const *args, LogStoragePrint print) {
    bool const list = strcmp(args, "list") == 0;
    bool const erase = strcmp(args, "erase") == 0;
    bool const test = strncmp(args, "test ", 5) == 0;
    bool const check = strncmp(args, "verify ", 7) == 0;
    bool const read = strncmp(args, "read ", 5) == 0;
    if (!list && !erase && !test && !check && !read) {
        print("usage: log list | read <n> <offset> <len> | erase | test <kB> | verify <n>\r\n");
        return;
    }
    if (!log_storage_lock()) {
        print_no_chip(print);
        return;
    }
    if (!list && flashlog_writing()) {
        print("a log is being written: log stop first\r\n");
    } else if (read) {
        cmd_read(args + 5, print);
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
