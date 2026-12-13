# Logging (blackbox)

Status: logging on `nexus_xr`
([![pending verify #43](https://img.shields.io/badge/pending_verify-%2343-yellow)](https://github.com/heimdall-suite/heimdall-helm/issues/43)):
every raw IMU sample at 4 kHz and the state at every servo frame, to its
W25N02KV flash
([![done #127](https://img.shields.io/badge/done-%23127-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/127)).
`log start` and `log stop` are bench-tested; the switch on
`log.record.ch` isn't yet. The other boards' storage is
[![planned #44](https://img.shields.io/badge/planned-%2344-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/44)
(`matek_h743`, SD card) and
[![planned #45](https://img.shields.io/badge/planned-%2345-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/45)
(`afroflight32`, SPI NOR). Playback and the spectrogram are
heimdall-configurator#6. See [README.md](README.md) for how this page
fits with the rest of the architecture docs.

## What's logged

One log file per run, in Helm's own format (`lib/blackbox/hbb.h`, "hbb"):
records with a type byte and a length, so a reader skips types it doesn't
know. The same C code writes it on the board and reads it on the PC
(`tools/blackbox/hbbdump`) and in the tests (`tests/test_hbb.c`).

| Record | When | Holds |
|---|---|---|
| `HBB_HEADER` | first | board, firmware, the IMU's configured and measured rate, the servo frame period, the raw samples' scale, the board's chip-to-board matrix, the rotation and gyro bias in use, whether `imu calibrate` was run |
| `HBB_PARAMS` | second | every setting by name, so a log can be replayed with the settings it was written with |
| `HBB_IMU` | every IMU read (~50 Hz) | every sample since the last read, ~80 at 4 kHz: accel and gyro, raw LSB, chip axes, as the chip delivered them after its own anti-alias filter (997 Hz). Numbered from boot: a jump in the numbers is a gap |
| `HBB_STATE` | every servo frame | attitude (pitch, roll, rates, status, trust), the receiver's status and 16 channels, Pitch's mode and target, the outputs in µs, the link (RSSI, LQ, SNR) |
| `HBB_STATS` | every second and at the end | records dropped because the buffer was full, bytes lost because the flash was full, the IMU's measured rate |

On `nexus_xr` at a 250 Hz servo frame that's about 73 kB/s: 48 kB/s of IMU
samples and 23 kB/s of state. The 256 MB flash holds about an hour.

**Why 4 kHz and 997 Hz** (decided 2026-12-12): the engines run at
367-667 Hz, once per revolution. At 4 kHz the chip can show up to 2 kHz,
so the fundamental and its second harmonic up to about 1.3 kHz are in the
log as they are, for the spectrogram. The chip's own anti-alias filter at
997 Hz stops what's higher from folding back. Attitude is unaffected: it
uses the mean of each 20 ms read.

## Capture

`lib/blackbox/blackbox.c`. Logging never holds up the IMU or the flight
chain:

- The IMU task calls the blackbox's tap after every read with that read's
  raw samples (`imu_set_raw_listener()`). The tap frames them as an
  `HBB_IMU` record and copies it into a 32 KB buffer, and that's all: no
  lock, no flash.
- The servo stage wakes the blackbox task after every frame
  (`servo_set_frame_listener()`). That task, at background priority,
  writes an `HBB_STATE` record, moves the buffer's records to the flash and
  writes `HBB_STATS` once a second. It's the only one that writes a log.
- If the buffer is full, the IMU record is dropped and counted, and the
  count goes in the next `HBB_STATS`. If the flash fills up, the log ends
  (`log status`: `flash full`).

**On and off:**
- **The switch** on `log.record.ch` (CH1-16, none by default;
  reboot-only), the Log function's one input, resolved in the mapping
  like Pitch's (`lib/mapping`); Log drives no output:
  logging is on while the channel is above the middle of its upper half.
  The switch being on when the receiver first comes in starts a log too.
  While the receiver is in failsafe the switch is ignored, so a lost link
  doesn't stop a log.
- **`log start` / `log stop`** from the CLI.

The radio sees whether it's logging: telemetry fields log state (0 off,
1 recording, 2 fault: flash full or a write failed) and flash in use
(%), set by the blackbox task once a second. Over S.Port they're DIY IDs
`0x5108` and `0x5105`; over CRSF they ride Helm's own frame 0x7E, which
the GX15's function script `helmtl.lua` turns into the sensors `Log` and
`Flsh` ([telemetry.md](telemetry.md), [tools/radio](../../tools/radio/README.md)).

On the bench (2026-12-12):
- **Logs of 13-29 s:** no gaps in the sample numbers, nothing dropped,
  and at most 1.1 KB of the 32 KB buffer used. The IMU measured
  4021.8 Hz, and the state came every frame at 250 Hz.
- **CPU while logging:** the IMU task 8 %, the blackbox task 8 %; the
  board is asleep 80 % of the time.
- **Rebooting mid-log** left a log that reads up to the cut.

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

- How the configurator downloads a log. `log_storage_read()` streams a
  piece of a log to a sink that frames it for its transport; the CLI's
  `log read` (raw bytes between a `data` and an `end` line) is the first,
  used by `tools/blackbox/download.py` at about 530 kB/s. A configurator
  protocol would be another sink. Per 64 KiB on `nexus_xr`: flash 100 ms,
  CRC 26 ms bit by bit (about 3 ms from a table), USB 75 ms. USB sends
  from its own copy (`usb_cdc_write_queued()`) while the next page is
  read, so the flash read is the limit; a faster flash SPI clock than
  13.5 MHz would be the next step if it's ever needed.
- Replaying a log through the attitude filter on the PC.
- afroflight32: AoA logged 200 Hz IMU and state on its 2 MB flash, about
  8 minutes; the same would fit Helm there (#45), not the 4 kHz stream.
