# Logging (blackbox)

Status: the storage half is in, on `nexus_xr` only
([![done #127](https://img.shields.io/badge/done-%23127-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/127)):
logs written to and read back from its W25N02KV flash, from the CLI.
Nothing logs yet. What is logged, the format and the capture task are
[![planned #43](https://img.shields.io/badge/planned-%2343-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/43);
the other boards' storage is
[![planned #44](https://img.shields.io/badge/planned-%2344-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/44)
(`matek_h743`, SD card) and
[![planned #45](https://img.shields.io/badge/planned-%2345-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/45)
(`afroflight32`, SPI NOR). See [README.md](README.md) for how this page
fits with the rest of the architecture docs.

## Storage on SPI NAND (`lib/blackbox/`)

Three layers, split as the IMU's are:

| Layer | Where | Knows |
|---|---|---|
| Bus | `boards/nexus_xr/board.c`: `board_flash_spi()` | SPI2 and its chip select; bytes only |
| Chip | `lib/blackbox/w25n.c`, behind `nand.h` | the W25N's commands: page read and program, block erase, the bad-block marker, its ECC status |
| Log store | `lib/blackbox/flashlog.c` | logs as pages appended in order; no hardware, PC-tested (`tests/test_flashlog.c`) over a NAND in RAM |
| Lock and CLI | `lib/blackbox/log_storage.c` | the mutex every caller takes, mounting on first use, `log ...` and `diag flash` |

**No file system and no index to keep consistent.** Every page starts
with a 16-byte header: a magic number, the log's id, the page's number
in its log, how many payload bytes it holds (the top bit marks a log's
last page) and a CRC-16 over it all. A mount rebuilds the list of logs
from the first page of every block, about 0.2 s for the 2048 blocks.

- A log starts at a fresh block and fills the good blocks after it in
  order. Every page but the last is full: `flashlog_append()` writes a
  full page only when more data comes, so `flashlog_end()` always has a
  last page to mark.
- A block is erased just before it's written; `log erase` erases the
  used blocks, and the next log starts at block 0 again. An erase cut
  short is harmless: the mount stops at the first erased block, and
  what's left after it is erased before it's written over.
- Bad blocks from the factory are skipped. A block that fails an erase
  or a write is marked bad, and the pages already in it are copied to
  the next good block.
- **A power loss** costs the page being filled, at most 2032 bytes. On
  the next mount the log reads up to its last whole page and shows as
  `cut off`; a page left half written fails its ECC or CRC and doesn't
  count.

On `nexus_xr` (bench, 2026-12-12): JEDEC ID EF AA22, 2048 blocks of 64
pages of 2 KiB, no bad blocks. Writing runs at about 705 kB/s (2.8 ms a
page, mostly the transfer at 13.5 MHz), against the 24 kB/s #43
expects; reading at about 625 kB/s. Power pulled 35 MB into a write: the
two logs before it and the cut one all read back without an error.

## Not decided yet

What's logged, the record format, the sample rates, turning logging on
and off, and how a log gets to the PC and the configurator: #43. From
other pages: logging is one of three consumers of
[sensor data](sensors.md), with the control loop and
[telemetry](telemetry.md).
