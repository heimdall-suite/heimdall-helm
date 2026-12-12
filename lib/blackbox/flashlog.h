#ifndef HELM_FLASHLOG_H
#define HELM_FLASHLOG_H

/* Logs on NAND flash (#127), written as pages appended in order. No file
   system: every page carries its log's id and its own number, and the
   index is rebuilt at mount by reading the first page of each block.
   Nothing to keep consistent, so a power loss can't corrupt it: the log
   being written then reads up to its last whole page.

   - A log starts at a fresh block and takes the good blocks after it.
     Bad blocks are skipped; a block that fails an erase or write is
     marked bad and its pages copied to the next one.
   - A block is erased just before it's written. `flashlog_erase_all()`
     erases the used part, so the next log starts at block 0 again.
   - Not thread-safe: one caller at a time (blackbox_storage.c locks). */

#include <stdbool.h>
#include <stdint.h>

#include "nand.h"

#define FLASHLOG_MAX_BLOCKS 2048U /* the W25N02KV */
#define FLASHLOG_MAX_PAGE_SIZE 2048U
#define FLASHLOG_MAX_LOGS 64U
#define FLASHLOG_HEADER_BYTES 16U

typedef enum {
    FLASHLOG_OK,
    FLASHLOG_NO_CHIP,    /* not mounted: the chip didn't answer */
    FLASHLOG_FULL,       /* no free block, or FLASHLOG_MAX_LOGS logs */
    FLASHLOG_NOT_OPEN,   /* append/end without begin */
    FLASHLOG_OPEN,       /* begin/erase while a log is being written */
    FLASHLOG_NO_LOG,     /* no log with that index */
    FLASHLOG_BAD_PAGE,   /* a page read back wrong: ECC, header or CRC */
    FLASHLOG_IO,         /* the chip failed and nothing could be done */
} FlashLogResult;

typedef struct {
    uint32_t id;         /* counts up from 1; starts over after an erase */
    uint32_t firstBlock;
    uint32_t pages;
    uint32_t bytes;
    bool closed;         /* ended by flashlog_end(), not cut off */
} FlashLogInfo;

typedef struct {
    uint32_t badBlocks;     /* found at mount, and marked since */
    uint32_t retiredBlocks; /* marked bad since mount */
    uint32_t freeBytes;     /* room for new data */
    uint32_t droppedBytes;  /* appended while full, since mount */
} FlashLogStats;

/* Initialises the chip (nand_init()) and rebuilds the index. */
FlashLogResult flashlog_mount(void);
NandGeometry const *flashlog_geometry(void);
void flashlog_stats(FlashLogStats *out);

uint8_t flashlog_count(void);
bool flashlog_info(uint8_t index, FlashLogInfo *out); /* oldest first */

/* Writing: begin, append any amount, end. Pages go to the chip as they
   fill; the last one at end(). */
FlashLogResult flashlog_begin(uint32_t *id);
FlashLogResult flashlog_append(void const *data, uint32_t len);
FlashLogResult flashlog_end(void);
bool flashlog_writing(void);

/* Up to len bytes of log `index` from `offset`; *got is how many (0 at
   the end). Each page's header and CRC are checked. */
FlashLogResult flashlog_read(uint8_t index, uint32_t offset, void *buf, uint32_t len, uint32_t *got);

FlashLogResult flashlog_erase_all(void);

char const *flashlog_result_name(FlashLogResult r);

#endif /* HELM_FLASHLOG_H */
