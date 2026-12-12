/* Winbond W25N SPI NAND (#127): the nexus_xr's W25N02KV, 2 Gbit. The
   W25N01GV (1 Gbit) differs only in size and is known too. Commands and
   registers from Winbond's datasheets; the board's SPI glue
   (board_flash_spi()) only moves bytes.

   The chip has its own ECC, on by default: a read reports whether it
   corrected the page or couldn't. Reads use the buffer mode (BUF = 1):
   0x13 loads a page into the chip's buffer, 0x03 reads bytes from it.
   Writes go the other way: 0x02 loads the buffer, 0x10 programs it.

   Page addresses are 24 bits (block * 64 + page): the W25N02KV has
   131072 pages, more than the 16 bits the W25N01GV's datasheet shows
   with a dummy byte in front. Linux's spinand driver sends three address
   bytes for both. */
#include "board_features.h"
#if HELM_HAS_SPI_NAND

#include "nand.h"

#include "FreeRTOS.h"
#include "board.h"
#include "task.h"

#define CMD_RESET 0xFFU
#define CMD_JEDEC_ID 0x9FU
#define CMD_READ_STATUS 0x0FU
#define CMD_WRITE_STATUS 0x1FU
#define CMD_WRITE_ENABLE 0x06U
#define CMD_BLOCK_ERASE 0xD8U
#define CMD_PROGRAM_LOAD 0x02U /* resets the rest of the buffer to 0xFF */
#define CMD_PROGRAM_EXECUTE 0x10U
#define CMD_PAGE_READ 0x13U
#define CMD_READ 0x03U

#define REG_PROTECTION 0xA0U /* block protect bits: all set at power-up */
#define REG_CONFIG 0xB0U
#define REG_STATUS 0xC0U

#define CONFIG_ECC_E 0x10U
#define CONFIG_BUF 0x08U

#define STATUS_BUSY 0x01U
#define STATUS_E_FAIL 0x04U
#define STATUS_P_FAIL 0x08U
#define STATUS_ECC_MASK 0x30U
#define STATUS_ECC_UNCORRECTABLE 0x20U /* ECC-1:0 = 10 */

#define MANUFACTURER_WINBOND 0xEFU
#define PAGE_SIZE 2048U
#define SPARE_BAD_BLOCK_MARKER PAGE_SIZE /* the spare area's first byte */
#define PAGES_PER_BLOCK 64U

/* Datasheet maxima: reset 0.5 ms (while busy), page read 60 us with ECC,
   program 0.7 ms, block erase 10 ms. With room on top. */
#define RESET_MS 2U
#define READ_TIMEOUT_MS 2U
#define PROGRAM_TIMEOUT_MS 5U
#define ERASE_TIMEOUT_MS 20U

/* The page in the chip's buffer, so reading two parts of one page loads
   it once (the log store's mount reads the bad-block marker and the
   header of every block's first page). A program fills the buffer with
   its own data; an erase or a failure leaves it unknown. */
#define NO_PAGE 0xFFFFFFFFU
static uint32_t loadedPage = NO_PAGE;
static bool loadedEccOk;

static bool write_status(uint8_t reg, uint8_t value) {
    uint8_t const cmd[3] = {CMD_WRITE_STATUS, reg, value};
    return board_flash_spi(cmd, sizeof(cmd), NULL, NULL, 0U);
}

static bool read_status(uint8_t reg, uint8_t *value) {
    uint8_t const cmd[2] = {CMD_READ_STATUS, reg};
    return board_flash_spi(cmd, sizeof(cmd), NULL, value, 1U);
}

static bool write_enable(void) {
    uint8_t const cmd = CMD_WRITE_ENABLE;
    return board_flash_spi(&cmd, 1U, NULL, NULL, 0U);
}

/* Polls until not busy. A read or program is over in well under a tick,
   so it spins; an erase takes a few ms, so after the first tick it gives
   the CPU away between polls. *status is the last status read. */
static bool wait_ready(uint32_t timeoutMs, uint8_t *status) {
    TickType_t const start = xTaskGetTickCount();
    for (;;) {
        if (!read_status(REG_STATUS, status)) {
            return false;
        }
        if ((*status & STATUS_BUSY) == 0U) {
            return true;
        }
        TickType_t const waited = xTaskGetTickCount() - start;
        if (waited > pdMS_TO_TICKS(timeoutMs)) {
            return false;
        }
        if (waited > 0U) {
            vTaskDelay(1);
        }
    }
}

static bool page_command(uint8_t op, uint32_t page) {
    uint8_t const cmd[4] = {op, (uint8_t)(page >> 16), (uint8_t)(page >> 8), (uint8_t)page};
    return board_flash_spi(cmd, sizeof(cmd), NULL, NULL, 0U);
}

bool nand_init(NandGeometry *geo) {
    board_flash_spi_init();

    loadedPage = NO_PAGE;
    uint8_t const reset = CMD_RESET;
    if (!board_flash_spi(&reset, 1U, NULL, NULL, 0U)) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(RESET_MS));

    /* 0x9F, a dummy byte, then manufacturer and two device bytes. */
    uint8_t const idCmd[2] = {CMD_JEDEC_ID, 0x00U};
    uint8_t id[3] = {0};
    if (!board_flash_spi(idCmd, sizeof(idCmd), NULL, id, sizeof(id))) {
        return false;
    }
    geo->jedecId = (uint32_t)id[0] << 16 | (uint32_t)id[1] << 8 | id[2];
    if (id[0] != MANUFACTURER_WINBOND || id[1] != 0xAAU) {
        return false;
    }
    if (id[2] == 0x21U) {
        geo->blocks = 1024U; /* W25N01GV */
    } else if (id[2] == 0x22U) {
        geo->blocks = 2048U; /* W25N02KV */
    } else {
        return false;
    }
    geo->pagesPerBlock = PAGES_PER_BLOCK;
    geo->pageSize = PAGE_SIZE;

    /* Writable: no block protected. ECC on and buffer reads, whatever the
       chip came up with. */
    uint8_t config = 0U;
    if (!write_status(REG_PROTECTION, 0x00U) || !read_status(REG_CONFIG, &config)) {
        return false;
    }
    uint8_t const want = (uint8_t)(config | CONFIG_ECC_E | CONFIG_BUF);
    if (want != config && !write_status(REG_CONFIG, want)) {
        return false;
    }
    uint8_t protection = 0xFFU;
    return read_status(REG_PROTECTION, &protection) && read_status(REG_CONFIG, &config) &&
           (protection & 0x7CU) == 0U && (config & (CONFIG_ECC_E | CONFIG_BUF)) == (CONFIG_ECC_E | CONFIG_BUF);
}

/* *eccOk false if the chip's ECC couldn't correct the page; the bytes
   are read anyway. */
static bool read(uint32_t page, uint16_t column, void *buf, uint16_t len, bool *eccOk) {
    if (page != loadedPage) {
        uint8_t status = 0U;
        loadedPage = NO_PAGE;
        if (!page_command(CMD_PAGE_READ, page) || !wait_ready(READ_TIMEOUT_MS, &status)) {
            return false;
        }
        loadedPage = page;
        loadedEccOk = (status & STATUS_ECC_MASK) != STATUS_ECC_UNCORRECTABLE;
    }
    *eccOk = loadedEccOk;
    /* 0x03, the column, a dummy byte, then the data. */
    uint8_t const cmd[4] = {CMD_READ, (uint8_t)(column >> 8), (uint8_t)column, 0x00U};
    if (!board_flash_spi(cmd, sizeof(cmd), NULL, (uint8_t *)buf, len)) {
        loadedPage = NO_PAGE;
        return false;
    }
    return true;
}

bool nand_read_page(uint32_t page, uint16_t column, void *buf, uint16_t len) {
    bool eccOk = false;
    return read(page, column, buf, len, &eccOk) && eccOk;
}

static bool program(uint32_t page, uint16_t column, void const *data, uint16_t len) {
    uint8_t const cmd[3] = {CMD_PROGRAM_LOAD, (uint8_t)(column >> 8), (uint8_t)column};
    uint8_t status = 0U;
    loadedPage = NO_PAGE;
    return write_enable() && board_flash_spi(cmd, sizeof(cmd), (uint8_t const *)data, NULL, len) &&
           page_command(CMD_PROGRAM_EXECUTE, page) && wait_ready(PROGRAM_TIMEOUT_MS, &status) &&
           (status & STATUS_P_FAIL) == 0U;
}

bool nand_program_page(uint32_t page, void const *data, uint16_t len) {
    return program(page, 0U, data, len);
}

bool nand_erase_block(uint32_t block) {
    uint8_t status = 0U;
    loadedPage = NO_PAGE;
    return write_enable() && page_command(CMD_BLOCK_ERASE, block * PAGES_PER_BLOCK) &&
           wait_ready(ERASE_TIMEOUT_MS, &status) && (status & STATUS_E_FAIL) == 0U;
}

/* The factory marks a bad block with a byte other than 0xFF at the start
   of its first page's spare area. The marker is read even when the page
   fails its ECC: a page cut off by a power loss mid-write does, and its
   block is fine once erased. A failed bus read counts as bad. */
bool nand_block_bad(uint32_t block) {
    uint8_t marker = 0x00U;
    bool eccOk = false;
    return !read(block * PAGES_PER_BLOCK, SPARE_BAD_BLOCK_MARKER, &marker, 1U, &eccOk) || marker != 0xFFU;
}

bool nand_mark_bad(uint32_t block) {
    uint8_t const marker = 0x00U;
    return program(block * PAGES_PER_BLOCK, SPARE_BAD_BLOCK_MARKER, &marker, 1U);
}

#endif /* HELM_HAS_SPI_NAND */
