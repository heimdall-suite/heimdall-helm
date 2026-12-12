/* Logs on NAND, pages appended in order (#127). See flashlog.h for the
   rules; this is how.

   Each page starts with a 16-byte header:
     magic  u32  "HLBL"
     id     u32  the log's id
     seq    u32  the page's number in its log, from 0
     used   u16  payload bytes in this page; the top bit marks the log's
                 last page, written by flashlog_end()
     crc    u16  CRC-16/CCITT over the header's first 14 bytes and the
                 payload
   Every page but a log's last is full: append() writes a full page only
   once more data comes, so end() always has the last one to mark.

   Mount reads each good block's first page. A block whose page 0 has
   seq 0 starts a log; one whose page 0 carries on the log before it
   (same id, the next seq) belongs to it. The first erased block ends the
   used area. In a log's last block, a binary search finds the last page
   written, and that page is read whole: a power loss can leave it half
   written, and then it doesn't count. */
#include "board_features.h"
#if HELM_HAS_SPI_NAND

#include "flashlog.h"

#include <string.h>

#define MAGIC 0x4C424C48U /* "HLBL" in memory, little-endian */
#define USED_LAST 0x8000U
#define USED_MASK 0x7FFFU

typedef struct {
    uint32_t magic;
    uint32_t id;
    uint32_t seq;
    uint16_t used;
    uint16_t crc;
} PageHeader;

typedef char header_is_16_bytes[sizeof(PageHeader) == FLASHLOG_HEADER_BYTES ? 1 : -1];

typedef struct {
    uint32_t id;
    uint32_t firstBlock;
    uint32_t lastBlock;
    uint32_t lastBlockSeq; /* seq of lastBlock's first page */
    uint32_t pages;        /* on the chip */
    uint16_t lastUsed;     /* payload bytes in the last page */
    bool closed;
} LogEntry;

static bool mounted;
static NandGeometry geo;
static uint16_t payloadMax;
static uint8_t badMap[FLASHLOG_MAX_BLOCKS / 8U];
static LogEntry logs[FLASHLOG_MAX_LOGS];
static uint8_t logCount;
static uint32_t usedEnd; /* the first block after the used area */
static FlashLogStats stats;

/* The page being filled, and one for reads and copies. scratchPage is
   the page in scratch that check_page() last passed, so reading a page
   in small pieces reads it from the chip once. */
#define NO_PAGE 0xFFFFFFFFU
static uint8_t page[FLASHLOG_MAX_PAGE_SIZE];
static uint8_t scratch[FLASHLOG_MAX_PAGE_SIZE];
static uint32_t scratchPage = NO_PAGE;
static uint16_t scratchUsed;

/* The writer. wPage == pagesPerBlock: wBlock is full, the next page
   goes to the next good block. */
static bool open;
static bool full; /* nothing more fits after the page buffer */
static bool lost; /* the page buffer couldn't be written either */
static LogEntry *wLog;
static uint32_t wBlock;
static uint16_t wPage;
static uint16_t wUsed;

/* Where the last read found its block, so reading a log in order doesn't
   walk the bad-block map from the start for every page. */
static bool cacheValid;
static uint8_t cacheLog;
static uint32_t cacheIndex; /* the log's cacheIndex-th block... */
static uint32_t cacheBlock; /* ...is this one */

static bool is_bad(uint32_t b) {
    return (badMap[b / 8U] & (1U << (b % 8U))) != 0U;
}

static void set_bad(uint32_t b) {
    badMap[b / 8U] = (uint8_t)(badMap[b / 8U] | (1U << (b % 8U)));
    stats.badBlocks++;
}

static uint32_t next_good(uint32_t from) {
    while (from < geo.blocks && is_bad(from)) {
        from++;
    }
    return from;
}

/* Worn out: never used again, and marked so the next mount knows. */
static void retire(uint32_t b) {
    set_bad(b);
    stats.retiredBlocks++;
    (void)nand_mark_bad(b);
    cacheValid = false;
}

/* The first good block from `from` that erases, retiring the ones that
   don't. geo.blocks if none is left. */
static uint32_t prepare_block(uint32_t from) {
    for (uint32_t b = next_good(from); b < geo.blocks; b = next_good(b + 1U)) {
        if (nand_erase_block(b)) {
            return b;
        }
        retire(b);
    }
    return geo.blocks;
}

static uint16_t crc16(uint16_t crc, uint8_t const *data, uint32_t len) {
    for (uint32_t i = 0; i < len; i++) {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc & 0x8000U) != 0U ? (uint16_t)((crc << 1) ^ 0x1021U) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static uint16_t page_crc(uint8_t const *p, uint16_t used) {
    return crc16(crc16(0xFFFFU, p, FLASHLOG_HEADER_BYTES - 2U), &p[FLASHLOG_HEADER_BYTES], used);
}

static bool all_erased(uint8_t const *p, uint32_t len) {
    for (uint32_t i = 0; i < len; i++) {
        if (p[i] != 0xFFU) {
            return false;
        }
    }
    return true;
}

static bool page_erased(uint32_t pg) {
    uint8_t h[FLASHLOG_HEADER_BYTES];
    return nand_read_page(pg, 0U, h, sizeof(h)) && all_erased(h, sizeof(h));
}

/* Reads page pg whole into scratch and checks it is page `seq` of log
   `id`. */
static bool check_page(uint32_t pg, uint32_t id, uint32_t seq, uint16_t *used, bool *last) {
    scratchPage = NO_PAGE;
    if (!nand_read_page(pg, 0U, scratch, geo.pageSize)) {
        return false;
    }
    PageHeader h;
    memcpy(&h, scratch, sizeof(h));
    uint16_t const u = (uint16_t)(h.used & USED_MASK);
    if (h.magic != MAGIC || h.id != id || h.seq != seq || u > payloadMax || h.crc != page_crc(scratch, u)) {
        return false;
    }
    *used = u;
    *last = (h.used & USED_LAST) != 0U;
    scratchPage = pg;
    scratchUsed = u;
    return true;
}

/* How far the log's last block was written, and whether its last page
   came through whole. */
static void finalise(LogEntry *L) {
    uint32_t const base = L->lastBlock * geo.pagesPerBlock;
    /* Page 0 is written (mount read it); find the first erased page. */
    uint32_t lo = 1U;
    uint32_t hi = geo.pagesPerBlock;
    while (lo < hi) {
        uint32_t const mid = (lo + hi) / 2U;
        if (page_erased(base + mid)) {
            hi = mid;
        } else {
            lo = mid + 1U;
        }
    }
    L->pages = L->lastBlockSeq + lo;

    uint16_t used = 0U;
    bool last = false;
    if (check_page(base + lo - 1U, L->id, L->pages - 1U, &used, &last)) {
        L->lastUsed = used;
        L->closed = last;
    } else {
        /* Cut off mid-write: the page before it is a full one. */
        L->pages--;
        L->lastUsed = payloadMax;
        L->closed = false;
    }
}

static uint32_t flushed_bytes(LogEntry const *L) {
    return L->pages == 0U ? 0U : (L->pages - 1U) * payloadMax + L->lastUsed;
}

FlashLogResult flashlog_mount(void) {
    mounted = false;
    open = false;
    full = false;
    lost = false;
    cacheValid = false;
    scratchPage = NO_PAGE;
    logCount = 0U;
    usedEnd = 0U;
    memset(badMap, 0, sizeof(badMap));
    stats = (FlashLogStats){0};

    geo = (NandGeometry){0};
    if (!nand_init(&geo) || geo.blocks == 0U || geo.blocks > FLASHLOG_MAX_BLOCKS || geo.pagesPerBlock == 0U ||
        geo.pageSize <= FLASHLOG_HEADER_BYTES || geo.pageSize > FLASHLOG_MAX_PAGE_SIZE) {
        return FLASHLOG_NO_CHIP;
    }
    payloadMax = (uint16_t)(geo.pageSize - FLASHLOG_HEADER_BYTES);

    bool ended = false;
    LogEntry *cur = NULL;
    for (uint32_t b = 0; b < geo.blocks; b++) {
        if (nand_block_bad(b)) {
            set_bad(b);
            continue;
        }
        if (ended) {
            continue; /* only counting bad blocks now */
        }
        uint8_t raw[FLASHLOG_HEADER_BYTES];
        bool const ok = nand_read_page(b * geo.pagesPerBlock, 0U, raw, sizeof(raw));
        if (ok && all_erased(raw, sizeof(raw))) {
            ended = true;
            usedEnd = b;
            continue;
        }
        usedEnd = b + 1U;
        PageHeader h;
        memcpy(&h, raw, sizeof(h));
        if (!ok || h.magic != MAGIC || (h.used & USED_MASK) > payloadMax) {
            cur = NULL; /* unreadable: no log's */
            continue;
        }
        if (cur != NULL && h.id == cur->id && h.seq == cur->lastBlockSeq + geo.pagesPerBlock) {
            cur->lastBlock = b;
            cur->lastBlockSeq = h.seq;
            continue;
        }
        if (h.seq != 0U || logCount == FLASHLOG_MAX_LOGS) {
            cur = NULL; /* the rest of a log whose start is gone */
            continue;
        }
        cur = &logs[logCount++];
        *cur = (LogEntry){.id = h.id, .firstBlock = b, .lastBlock = b, .lastBlockSeq = 0U};
    }
    if (!ended) {
        usedEnd = geo.blocks;
    }
    for (uint8_t i = 0; i < logCount; i++) {
        finalise(&logs[i]);
    }
    mounted = true;
    return FLASHLOG_OK;
}

NandGeometry const *flashlog_geometry(void) {
    return &geo;
}

void flashlog_stats(FlashLogStats *out) {
    *out = stats;
    out->freeBytes = 0U;
    if (!mounted) {
        return;
    }
    uint32_t pages = 0U;
    for (uint32_t b = usedEnd; b < geo.blocks; b++) {
        pages += is_bad(b) ? 0U : geo.pagesPerBlock;
    }
    if (open) {
        if (full) {
            return;
        }
        pages += (uint32_t)(geo.pagesPerBlock - wPage); /* the buffer's page among them */
    }
    out->freeBytes = pages * payloadMax - (open ? wUsed : 0U);
}

uint8_t flashlog_count(void) {
    return mounted ? logCount : 0U;
}

bool flashlog_info(uint8_t index, FlashLogInfo *out) {
    if (!mounted || index >= logCount) {
        return false;
    }
    LogEntry const *L = &logs[index];
    out->id = L->id;
    out->firstBlock = L->firstBlock;
    out->pages = L->pages;
    out->bytes = flushed_bytes(L);
    out->closed = L->closed;
    if (open && L == wLog) {
        out->bytes = L->pages * payloadMax + wUsed; /* its pages are all full */
    }
    return true;
}

bool flashlog_writing(void) {
    return open;
}

FlashLogResult flashlog_begin(uint32_t *id) {
    if (!mounted) {
        return FLASHLOG_NO_CHIP;
    }
    if (open) {
        return FLASHLOG_OPEN;
    }
    if (logCount == FLASHLOG_MAX_LOGS) {
        return FLASHLOG_FULL;
    }
    uint32_t const b = prepare_block(usedEnd);
    if (b >= geo.blocks) {
        return FLASHLOG_FULL;
    }
    uint32_t const newId = logCount > 0U ? logs[logCount - 1U].id + 1U : 1U;
    wLog = &logs[logCount++];
    *wLog = (LogEntry){.id = newId, .firstBlock = b, .lastBlock = b, .lastBlockSeq = 0U};
    wBlock = b;
    wPage = 0U;
    wUsed = 0U;
    usedEnd = b + 1U;
    open = true;
    full = false;
    lost = false;
    *id = newId;
    return FLASHLOG_OK;
}

/* The program of page wPage in wBlock failed: copy the pages before it
   to the next good block and carry on there. False if no block is left
   or an old page can't be read back. */
static bool relocate(void) {
    uint32_t const old = wBlock;
    uint32_t from = old + 1U;
    for (;;) {
        uint32_t const b = prepare_block(from);
        if (b >= geo.blocks) {
            return false;
        }
        bool copied = true;
        scratchPage = NO_PAGE;
        for (uint16_t p = 0; p < wPage && copied; p++) {
            if (!nand_read_page(old * geo.pagesPerBlock + p, 0U, scratch, geo.pageSize)) {
                return false; /* the old block's data is gone too */
            }
            copied = nand_program_page(b * geo.pagesPerBlock + p, scratch, geo.pageSize);
        }
        if (copied) {
            retire(old);
            if (wLog->firstBlock == old) {
                wLog->firstBlock = b;
            }
            wLog->lastBlock = b;
            wBlock = b;
            usedEnd = b + 1U;
            return true;
        }
        retire(b);
        from = b + 1U;
    }
}

/* Writes the page buffer as the log's next page. */
static FlashLogResult flush_page(bool last) {
    if (wPage == geo.pagesPerBlock) {
        uint32_t const b = prepare_block(wBlock + 1U);
        if (b >= geo.blocks) {
            return FLASHLOG_FULL;
        }
        wBlock = b;
        wPage = 0U;
        wLog->lastBlock = b;
        wLog->lastBlockSeq = wLog->pages;
        usedEnd = b + 1U;
    }
    PageHeader h = {.magic = MAGIC,
                    .id = wLog->id,
                    .seq = wLog->pages,
                    .used = (uint16_t)(wUsed | (last ? USED_LAST : 0U)),
                    .crc = 0U};
    memcpy(page, &h, sizeof(h));
    h.crc = page_crc(page, wUsed);
    memcpy(page, &h, sizeof(h));
    while (!nand_program_page(wBlock * geo.pagesPerBlock + wPage, page, (uint16_t)(FLASHLOG_HEADER_BYTES + wUsed))) {
        if (!relocate()) {
            return FLASHLOG_IO;
        }
    }
    wPage++;
    wLog->pages++;
    wLog->lastUsed = wUsed;
    wUsed = 0U;
    return FLASHLOG_OK;
}

/* Whether a page fits after the one in the buffer. */
static bool room_after_buffer(void) {
    return wPage + 1U < geo.pagesPerBlock || next_good(wBlock + 1U) < geo.blocks;
}

FlashLogResult flashlog_append(void const *data, uint32_t len) {
    if (!open) {
        return FLASHLOG_NOT_OPEN;
    }
    uint8_t const *src = (uint8_t const *)data;
    while (len > 0U && !full) {
        if (wUsed == payloadMax) {
            /* Kept for end() to write as the last page if nothing fits
               after it. */
            if (!room_after_buffer()) {
                full = true;
                break;
            }
            if (flush_page(false) != FLASHLOG_OK) {
                full = true;
                lost = true;
                break;
            }
        }
        uint32_t const room = (uint32_t)(payloadMax - wUsed);
        uint32_t const n = len < room ? len : room;
        memcpy(&page[FLASHLOG_HEADER_BYTES + wUsed], src, n);
        wUsed = (uint16_t)(wUsed + n);
        src += n;
        len -= n;
    }
    if (full) {
        stats.droppedBytes += len;
        return FLASHLOG_FULL;
    }
    return FLASHLOG_OK;
}

FlashLogResult flashlog_end(void) {
    if (!open) {
        return FLASHLOG_NOT_OPEN;
    }
    FlashLogResult const r = lost ? FLASHLOG_FULL : flush_page(true);
    wLog->closed = r == FLASHLOG_OK;
    open = false;
    return r;
}

FlashLogResult flashlog_read(uint8_t index, uint32_t offset, void *buf, uint32_t len, uint32_t *got) {
    *got = 0U;
    if (!mounted) {
        return FLASHLOG_NO_CHIP;
    }
    if (index >= logCount) {
        return FLASHLOG_NO_LOG;
    }
    LogEntry const *L = &logs[index];
    uint32_t const total = flushed_bytes(L);
    if (offset >= total || len == 0U) {
        return FLASHLOG_OK;
    }
    uint32_t const seq = offset / payloadMax;
    uint32_t const column = offset % payloadMax;

    /* The log's k-th good block. */
    uint32_t const k = seq / geo.pagesPerBlock;
    uint32_t i = 0U;
    uint32_t b = L->firstBlock;
    if (cacheValid && cacheLog == index && cacheIndex <= k) {
        i = cacheIndex;
        b = cacheBlock;
    }
    for (; i < k; i++) {
        b = next_good(b + 1U);
    }
    if (b >= geo.blocks) {
        return FLASHLOG_BAD_PAGE;
    }
    cacheValid = true;
    cacheLog = index;
    cacheIndex = k;
    cacheBlock = b;

    uint32_t const pg = b * geo.pagesPerBlock + seq % geo.pagesPerBlock;
    uint16_t used = scratchUsed;
    bool last = false;
    if ((pg != scratchPage && !check_page(pg, L->id, seq, &used, &last)) || column >= used) {
        return FLASHLOG_BAD_PAGE;
    }
    uint32_t n = (uint32_t)(used - column);
    n = n < len ? n : len;
    n = n < total - offset ? n : total - offset;
    memcpy(buf, &scratch[FLASHLOG_HEADER_BYTES + column], n);
    *got = n;
    return FLASHLOG_OK;
}

FlashLogResult flashlog_erase_all(void) {
    if (!mounted) {
        return FLASHLOG_NO_CHIP;
    }
    if (open) {
        return FLASHLOG_OPEN;
    }
    for (uint32_t b = 0; b < usedEnd; b++) {
        if (!is_bad(b) && !nand_erase_block(b)) {
            retire(b);
        }
    }
    logCount = 0U;
    usedEnd = 0U;
    cacheValid = false;
    scratchPage = NO_PAGE;
    return FLASHLOG_OK;
}

char const *flashlog_result_name(FlashLogResult r) {
    switch (r) {
    case FLASHLOG_OK:
        return "ok";
    case FLASHLOG_NO_CHIP:
        return "no flash chip";
    case FLASHLOG_FULL:
        return "full";
    case FLASHLOG_NOT_OPEN:
        return "no log open";
    case FLASHLOG_OPEN:
        return "a log is open";
    case FLASHLOG_NO_LOG:
        return "no such log";
    case FLASHLOG_BAD_PAGE:
        return "bad page";
    case FLASHLOG_IO:
        return "flash failed";
    }
    return "?";
}

#endif /* HELM_HAS_SPI_NAND */
