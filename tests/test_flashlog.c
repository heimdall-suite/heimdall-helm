/* PC tests for lib/blackbox/flashlog.c (#127): logs appended to NAND,
   read back, and found again after a remount, also when blocks are bad,
   wear out mid-log or the power goes mid-write. The NAND is a small
   one in RAM (nand.h) that refuses what a real chip can't do: writing a
   page twice without an erase. */
#include "flashlog.c"

#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(char const *what, bool ok) {
    printf("%s %s\n", ok ? "  ok  " : " FAIL ", what);
    failures += ok ? 0 : 1;
}

/* ---- The fake NAND: 16 blocks of 4 pages of 64 bytes ---- */

#define BLOCKS 16U
#define PPB 4U
#define PAGE 64U
#define PAYLOAD (PAGE - FLASHLOG_HEADER_BYTES)

typedef enum { ERASED, WRITTEN, GARBAGE } PageState;

static uint8_t mem[BLOCKS * PPB][PAGE];
static PageState state[BLOCKS * PPB];
static bool markedBad[BLOCKS];
static bool wornErase[BLOCKS];        /* erases fail */
static bool wornProgram[BLOCKS];      /* programs fail */
static int programsLeft = -1;         /* >= 0: the power goes after that many */
static bool cutHalfWritten;           /* ...leaving the next page half written */
static bool reprogrammed;             /* a page written twice: a bug */

static void nand_reset_all(void) {
    memset(mem, 0xFF, sizeof(mem));
    for (uint32_t i = 0; i < BLOCKS * PPB; i++) {
        state[i] = ERASED;
    }
    memset(markedBad, 0, sizeof(markedBad));
    memset(wornErase, 0, sizeof(wornErase));
    memset(wornProgram, 0, sizeof(wornProgram));
    programsLeft = -1;
    cutHalfWritten = false;
    reprogrammed = false;
}

bool nand_init(NandGeometry *g) {
    g->blocks = BLOCKS;
    g->pagesPerBlock = PPB;
    g->pageSize = PAGE;
    g->jedecId = 0xEFAA22U;
    return true;
}

bool nand_block_bad(uint32_t block) {
    return markedBad[block];
}

bool nand_mark_bad(uint32_t block) {
    markedBad[block] = true;
    return true;
}

bool nand_erase_block(uint32_t block) {
    if (wornErase[block]) {
        return false;
    }
    for (uint32_t p = 0; p < PPB; p++) {
        memset(mem[block * PPB + p], 0xFF, PAGE);
        state[block * PPB + p] = ERASED;
    }
    return true;
}

/* The power is off after the cut: nothing more is written. */
static bool powerOff;

bool nand_program_page(uint32_t pg, void const *data, uint16_t len) {
    if (powerOff) {
        return true; /* the writer can't tell; the chip has no power */
    }
    if (programsLeft == 0) {
        powerOff = true;
        if (cutHalfWritten) {
            state[pg] = GARBAGE;
        }
        return true;
    }
    if (programsLeft > 0) {
        programsLeft--;
    }
    if (state[pg] != ERASED) {
        reprogrammed = true;
    }
    if (wornProgram[pg / PPB]) {
        state[pg] = GARBAGE;
        return false;
    }
    memcpy(mem[pg], data, len);
    state[pg] = WRITTEN;
    return true;
}

bool nand_read_page(uint32_t pg, uint16_t column, void *buf, uint16_t len) {
    if (state[pg] == GARBAGE) {
        return false; /* the ECC can't correct it */
    }
    memcpy(buf, &mem[pg][column], len);
    return true;
}

/* ---- Helpers ---- */

/* Log `id`'s byte at `offset`, so any part can be checked on its own. */
static uint8_t pattern(uint32_t id, uint32_t offset) {
    return (uint8_t)(offset * 7U + id * 31U + (offset >> 8));
}

/* Appends `bytes` of the pattern in uneven chunks. */
static FlashLogResult write_log(uint32_t bytes, uint32_t *id) {
    FlashLogResult r = flashlog_begin(id);
    if (r != FLASHLOG_OK) {
        return r;
    }
    uint8_t chunk[37];
    uint32_t done = 0U;
    while (done < bytes) {
        uint32_t n = (done % 3U) + 1U + (done % 29U);
        n = n > sizeof(chunk) ? sizeof(chunk) : n;
        n = n > bytes - done ? bytes - done : n;
        for (uint32_t i = 0; i < n; i++) {
            chunk[i] = pattern(*id, done + i);
        }
        r = flashlog_append(chunk, n);
        if (r != FLASHLOG_OK) {
            return r;
        }
        done += n;
    }
    return FLASHLOG_OK;
}

/* Reads log `index` back in uneven pieces; true if it is `bytes` of its
   id's pattern. */
static bool read_matches(uint8_t index, uint32_t bytes) {
    FlashLogInfo info;
    if (!flashlog_info(index, &info) || info.bytes != bytes) {
        return false;
    }
    uint8_t buf[50];
    uint32_t offset = 0U;
    while (offset < bytes) {
        uint32_t got = 0U;
        uint32_t const want = 1U + offset % sizeof(buf);
        if (flashlog_read(index, offset, buf, want, &got) != FLASHLOG_OK || got == 0U) {
            return false;
        }
        for (uint32_t i = 0; i < got; i++) {
            if (buf[i] != pattern(info.id, offset + i)) {
                return false;
            }
        }
        offset += got;
    }
    uint32_t got = 1U;
    return flashlog_read(index, offset, buf, sizeof(buf), &got) == FLASHLOG_OK && got == 0U;
}

static uint32_t free_bytes(void) {
    FlashLogStats s;
    flashlog_stats(&s);
    return s.freeBytes;
}

/* ---- Tests ---- */

static void test_empty(void) {
    nand_reset_all();
    markedBad[3] = true; /* from the factory */
    check("mounts an empty chip", flashlog_mount() == FLASHLOG_OK);
    FlashLogStats s;
    flashlog_stats(&s);
    check("no logs", flashlog_count() == 0U);
    check("counts the factory bad block", s.badBlocks == 1U);
    check("room in every good block", s.freeBytes == (BLOCKS - 1U) * PPB * PAYLOAD);
    uint32_t got = 9U;
    uint8_t b;
    check("reading a log that isn't there", flashlog_read(0, 0, &b, 1, &got) == FLASHLOG_NO_LOG);
    check("append without begin", flashlog_append(&b, 1) == FLASHLOG_NOT_OPEN);
    check("end without begin", flashlog_end() == FLASHLOG_NOT_OPEN);
}

static void test_write_read_remount(void) {
    nand_reset_all();
    markedBad[2] = true; /* inside the first log */
    flashlog_mount();
    uint32_t id1 = 0, id2 = 0, id3 = 0;
    uint32_t const sizes[3] = {5U * PPB * PAYLOAD + 17U, PAYLOAD, 0U};
    check("writes a log over several blocks", write_log(sizes[0], &id1) == FLASHLOG_OK);
    check("a second begin while open", flashlog_begin(&id2) == FLASHLOG_OPEN);
    check("erase refused while open", flashlog_erase_all() == FLASHLOG_OPEN);
    check("ends it", flashlog_end() == FLASHLOG_OK);
    check("a log of exactly one page", write_log(sizes[1], &id2) == FLASHLOG_OK && flashlog_end() == FLASHLOG_OK);
    check("an empty log", write_log(sizes[2], &id3) == FLASHLOG_OK && flashlog_end() == FLASHLOG_OK);
    check("ids count up from 1", id1 == 1U && id2 == 2U && id3 == 3U);
    check("never writes a page twice", !reprogrammed);

    for (int pass = 0; pass < 2; pass++) {
        char const *when = pass == 0 ? "as written" : "after a remount";
        if (pass == 1) {
            check("remounts", flashlog_mount() == FLASHLOG_OK);
        }
        char what[80];
        snprintf(what, sizeof(what), "three logs, %s", when);
        check(what, flashlog_count() == 3U);
        for (uint8_t i = 0; i < 3; i++) {
            FlashLogInfo info;
            flashlog_info(i, &info);
            snprintf(what, sizeof(what), "log %u reads back, closed, %s", (unsigned)(i + 1U), when);
            check(what, read_matches(i, sizes[i]) && info.closed && info.id == i + 1U);
        }
    }
    FlashLogInfo info;
    flashlog_info(1, &info);
    check("each log starts at a fresh block", info.firstBlock == 7U);

    uint32_t id4 = 0;
    check("a new log after a remount gets the next id", write_log(10U, &id4) == FLASHLOG_OK && id4 == 4U);
    flashlog_end();
    check("and reads back", read_matches(3, 10U));
}

static void test_live_size(void) {
    nand_reset_all();
    flashlog_mount();
    uint32_t id = 0;
    write_log(PAYLOAD + 5U, &id);
    FlashLogInfo info;
    flashlog_info(0, &info);
    check("an open log's size counts what's buffered", info.bytes == PAYLOAD + 5U && !info.closed);
    check("free space counts the open block", free_bytes() == BLOCKS * PPB * PAYLOAD - PAYLOAD - 5U);
    flashlog_end();
}

static void test_power_cut(void) {
    for (int half = 0; half < 2; half++) {
        nand_reset_all();
        powerOff = false;
        flashlog_mount();
        programsLeft = 6;
        cutHalfWritten = half == 1;
        uint32_t id = 0;
        write_log(9U * PAYLOAD, &id); /* wants 9 pages; the power goes after 6 */
        flashlog_end();
        powerOff = false;
        programsLeft = -1;

        flashlog_mount();
        FlashLogInfo info;
        bool const found = flashlog_count() == 1U && flashlog_info(0, &info);
        check(half ? "cut mid-page: the half-written page doesn't count" : "cut between pages: six whole pages",
              found && info.pages == 6U && !info.closed && read_matches(0, 6U * PAYLOAD));

        uint32_t id2 = 0;
        check("the next log goes after it", write_log(30U, &id2) == FLASHLOG_OK && flashlog_end() == FLASHLOG_OK &&
                                               id2 == 2U && read_matches(1, 30U));
        check("and the cut one still reads", read_matches(0, 6U * PAYLOAD));
        check("never writes a page twice", !reprogrammed);
    }
}

static void test_worn_blocks(void) {
    nand_reset_all();
    flashlog_mount();
    wornProgram[1] = true; /* the log's second block: fails at its first page */
    wornErase[3] = true;
    uint32_t id = 0;
    uint32_t const bytes = 4U * PPB * PAYLOAD + 3U;
    check("writes past a block that fails to write and one that fails to erase",
          write_log(bytes, &id) == FLASHLOG_OK && flashlog_end() == FLASHLOG_OK);
    FlashLogStats s;
    flashlog_stats(&s);
    check("both retired", s.retiredBlocks == 2U && markedBad[1] && markedBad[3]);
    check("reads back", read_matches(0, bytes));
    flashlog_mount();
    check("and after a remount, with them bad", flashlog_count() == 1U && read_matches(0, bytes));

    /* A block failing mid-way: its first pages are copied on. */
    nand_reset_all();
    flashlog_mount();
    uint32_t id2 = 0;
    flashlog_begin(&id2);
    uint8_t b[PAYLOAD * 2U + 1U];
    for (uint32_t i = 0; i < sizeof(b); i++) {
        b[i] = pattern(id2, i);
    }
    flashlog_append(b, sizeof(b)); /* 2 pages written, 1 byte buffered */
    wornProgram[0] = true;
    uint8_t more[PAYLOAD];
    for (uint32_t i = 0; i < sizeof(more); i++) {
        more[i] = pattern(id2, sizeof(b) + i);
    }
    flashlog_append(more, sizeof(more)); /* the third page fails */
    check("a block that fails mid-way", flashlog_end() == FLASHLOG_OK);
    FlashLogInfo info;
    flashlog_info(0, &info);
    check("moves the log to the next block, pages copied", info.firstBlock == 1U && markedBad[0] &&
                                                                read_matches(0, sizeof(b) + sizeof(more)));
    flashlog_mount();
    check("and that survives a remount", flashlog_count() == 1U && read_matches(0, sizeof(b) + sizeof(more)));
}

static void test_full(void) {
    nand_reset_all();
    flashlog_mount();
    uint32_t id = 0;
    uint32_t const room = BLOCKS * PPB * PAYLOAD;
    check("fills the chip", write_log(room, &id) == FLASHLOG_OK);
    uint8_t x = 1;
    check("then refuses more", flashlog_append(&x, 1) == FLASHLOG_FULL);
    FlashLogStats s;
    flashlog_stats(&s);
    check("and counts what it dropped", s.droppedBytes == 1U && s.freeBytes == 0U);
    check("ends", flashlog_end() == FLASHLOG_OK);
    check("the full log reads back", read_matches(0, room));
    check("no room for another", flashlog_begin(&id) == FLASHLOG_FULL);

    check("erases", flashlog_erase_all() == FLASHLOG_OK && flashlog_count() == 0U);
    check("room again", free_bytes() == room);
    check("ids start over", write_log(5U, &id) == FLASHLOG_OK && id == 1U);
    flashlog_end();
    flashlog_mount();
    check("after a remount too", flashlog_count() == 1U && read_matches(0, 5U));
}

static void test_interrupted_erase(void) {
    /* Two logs, then an erase that only got through block 0: the rest of
       log 1 and all of log 2 are left. */
    nand_reset_all();
    flashlog_mount();
    uint32_t id = 0;
    write_log(2U * PPB * PAYLOAD, &id);
    flashlog_end();
    write_log(50U, &id);
    flashlog_end();
    nand_erase_block(0);
    flashlog_mount();
    check("an erase cut short leaves no log", flashlog_count() == 0U);
    check("the next log writes over what's left",
          write_log(3U * PPB * PAYLOAD, &id) == FLASHLOG_OK && flashlog_end() == FLASHLOG_OK && !reprogrammed);
    flashlog_mount();
    check("and reads back after a remount", flashlog_count() == 1U && read_matches(0, 3U * PPB * PAYLOAD));
}

static void test_many_logs(void) {
    nand_reset_all();
    flashlog_mount();
    uint32_t id = 0;
    for (uint32_t i = 0; i < BLOCKS; i++) {
        write_log(1U, &id);
        flashlog_end();
    }
    check("one block per log", flashlog_count() == BLOCKS && flashlog_begin(&id) == FLASHLOG_FULL);
    flashlog_mount();
    bool all = flashlog_count() == BLOCKS;
    for (uint8_t i = 0; i < BLOCKS && all; i++) {
        all = read_matches(i, 1U);
    }
    check("all of them after a remount", all);
}

int main(void) {
    test_empty();
    test_write_read_remount();
    test_live_size();
    test_power_cut();
    test_worn_blocks();
    test_full();
    test_interrupted_erase();
    test_many_logs();
    printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
