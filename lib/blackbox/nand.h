#ifndef HELM_NAND_H
#define HELM_NAND_H

/* What the log store (flashlog.h) needs from a NAND flash chip (#127):
   pages written whole and in order, blocks erased before writing, bad
   blocks marked. One chip file implements it (w25n.c); the PC tests fake
   it in RAM. Pages are counted from 0 over the whole chip: block b's
   first page is b * pagesPerBlock. */

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t blocks;
    uint16_t pagesPerBlock;
    uint16_t pageSize; /* main area, bytes */
    uint32_t jedecId;  /* as read: manufacturer, then device */
} NandGeometry;

/* Resets the chip, identifies it and unlocks it for writing. False if it
   doesn't answer or isn't a chip this driver knows. */
bool nand_init(NandGeometry *geo);

/* Marked bad, by the factory or by nand_mark_bad(). */
bool nand_block_bad(uint32_t block);
bool nand_mark_bad(uint32_t block);

/* False if the chip reports the erase or the write failed: the block is
   worn out, mark it bad. */
bool nand_erase_block(uint32_t block);
/* len bytes at the start of the page; the rest stays erased (0xFF). */
bool nand_program_page(uint32_t page, void const *data, uint16_t len);

/* len bytes from column `column` of the page. False if the bus failed or
   the chip's ECC couldn't correct the page. */
bool nand_read_page(uint32_t page, uint16_t column, void *buf, uint16_t len);

#endif /* HELM_NAND_H */
