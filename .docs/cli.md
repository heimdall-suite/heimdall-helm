# CLI

Status: implemented and bench-verified on both `matek_h743` (issue #1)
and `afroflight32` (#12/#13), and running on `nexus_xr` since its
bring-up (#125) — see "Which boards have it" below.

A command console the host reaches over what looks like a USB virtual COM
port, so the board can be talked to from a normal serial terminal without
any extra tooling on the host. "Looks like" is deliberate: on
`matek_h743` that's genuinely this chip's own native USB CDC-ACM device;
on `afroflight32` it's a plain UART (USART1) bridged through an onboard
USB-serial converter chip that does the actual USB side in external
hardware, confirmed against aoa-boat-controller's real firmware for that
exact physical board (see `lib/usb_cdc/stm32f1.c`'s own header comment).
The host-visible result is the same either way; how it gets there isn't
-- that's exactly what `lib/usb_cdc/`'s interface exists to hide from
everything above it.

## How it's wired

Five pieces, split the way [lib/README.md](../lib/README.md) describes
(chip-not-board for hardware, hardware-independent logic gets its own
folder too):

| Layer | Where | What it knows about |
|---|---|---|
| Transport | `lib/usb_cdc/` | Whatever byte-stream reaches the host as a COM port, one implementation per chip: `stm32h7.c` (native USB CDC-ACM) and `stm32f1.c` (a plain UART, see this page's intro) |
| Shell engine | `lib/shell/` | Nothing hardware — line editing, command dispatch, given bytes in/out as function pointers |
| This project's CLI | `lib/cli/` | Wires `shell` to `usb_cdc`, registers this project's own commands |
| ROM bootloader reboot | `lib/bootloader/` | Software jump into the chip's ROM bootloader, one implementation per chip (`stm32h7.c`: USB DFU; `stm32f1.c`: plain UART/AN3155, issue #28) |
| Bench diagnostics | `lib/diag/` | Bring-up/bench-only subcommands (`pipeline`, `wedge`), all dispatched through the CLI's single `diag` command |

`src/main.c` starts it with a single `cli_start()` call, gated on
`board_features.h`'s `HELM_FEATURE_CLI`.

## Which boards have it

Gated by three INDEPENDENT flags in each board's `board_features.h`, each
requiring its own bench-confirmed, from-real-source implementation before
it's turned on (see `lib/bootloader/stm32h7.c`'s header comment for the
standard) — not just "not built yet". Independent matters here: a board
can have a CLI without the other two (`lib/cli/cli.c` and `src/main.c`
both gate their `HELM_HAS_ROM_BOOTLOADER_JUMP`-dependent calls on that flag
specifically, not on `HELM_FEATURE_CLI` — issue #13 fixed both call sites
after finding they'd otherwise fail to link on exactly this board).

| Flag | Means |
|---|---|
| `HELM_FEATURE_CLI` | Build `lib/shell` + `lib/cli` + `lib/usb_cdc` and start the console task |
| `HELM_HAS_ROM_BOOTLOADER_JUMP` | This chip has a bench-confirmed software jump into its ROM bootloader, so the CLI's `dfu` command works -- not necessarily USB DFU class specifically, see the flag's own comment in `board_features.h` |
| `HELM_HAS_DEBUG_LED` | `board_led_toggle()` exists and its pin/polarity is bench-confirmed, so `lib/debug/heartbeat.c` has something to blink |

Badge color: green = closed issue, bench-verified on real hardware; grey
= not ported / no hardware to port to.

| Board | `HELM_FEATURE_CLI` | `HELM_HAS_ROM_BOOTLOADER_JUMP` | `HELM_HAS_DEBUG_LED` |
|---|---|---|---|
| `matek_h743` | [![bench-verified #1](https://img.shields.io/badge/bench--verified-%231-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/1) | [![bench-verified #1](https://img.shields.io/badge/bench--verified-%231-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/1)/[![#3](https://img.shields.io/badge/bench--verified-%233-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/3) <br />(USB DFU, `lib/bootloader/stm32h7.c`) | [![bench-verified #1](https://img.shields.io/badge/bench--verified-%231-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/1)/[![#3](https://img.shields.io/badge/bench--verified-%233-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/3) |
| `afroflight32` | [![bench-verified #13](https://img.shields.io/badge/bench--verified-%2313-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/13) | [![bench-verified #28](https://img.shields.io/badge/bench--verified-%2328-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/28) <br />(plain UART ROM bootloader, AN3155 protocol, `lib/bootloader/stm32f1.c`) | [![bench-verified #13](https://img.shields.io/badge/bench--verified-%2313-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/13) <br />(PB4 "CAL" LED) |
| `nexus_xr` | [![bench-verified #125](https://img.shields.io/badge/bench--verified-%23125-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/125) <br />(USB CDC, `lib/usb_cdc/stm32f7.c`) | [![bench-verified #125](https://img.shields.io/badge/bench--verified-%23125-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/125) <br />(USB DFU, `lib/bootloader/stm32f7.c`; the FC button is the fallback) | [![bench-verified #125](https://img.shields.io/badge/bench--verified-%23125-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/125) <br />(PC10) |

Getting `afroflight32`'s CLI actually working on the bench needed two
fixes beyond the transport/CLI wiring itself, both found during #13's
bring-up and both still in place as permanent fixes, not workarounds:

- `src/main.c` points `SCB->VTOR` at the firmware's own vector table
  (`g_pfnVectors`) on every board. A ROM bootloader's "Go" (F1 serial)
  or "leave" (F7 USB DFU) starts the firmware with a jump, not a real
  reset, so interrupt vectoring still points at the ROM's own table --
  on F1 the first real interrupt (SysTick) then hung forever; on F7,
  after a DFU flash, FreeRTOS's handler check (`configASSERT`, #104)
  stopped in `xPortStartScheduler`, and since the watchdog then only
  started with the scheduler, the board stayed off USB until a power
  cycle (the watchdog starts in `main()` since #144). This was F1-only
  until #104.
- `boards/afroflight32/FreeRTOSConfig.h`'s `configTOTAL_HEAP_SIZE` went
  from 6KB to 10KB -- 6KB was an unmeasured guess that turned out too
  small once `vTaskStartScheduler()`'s own IDLE/timer-service task
  creation is counted alongside this board's 8 application tasks +
  queues. Bisected via LED checkpoint markers (no debug probe available)
  before landing on this as the actual cause.

## Connecting

**`matek_h743`**: enumerates as a native CDC virtual COM port, VID:PID
`0483:5740` (deliberately different from the ROM bootloader's
`0483:df11`, so the host can tell "running app, CLI available" and
"sitting in DFU" apart on sight — see `boards/matek_h743/usbd_desc.c`).
Baud rate doesn't matter for a USB CDC device.

**`afroflight32`**: the "USB" port is an onboard USB-serial converter
chip, so the host sees THAT chip's own VID:PID (whatever silicon it is),
not anything this firmware controls — no descriptors to look at
here. `lib/usb_cdc/stm32f1.c` talks to it over USART1 at 115200 8N1;
the host's serial terminal needs to match that baud rate, unlike the
native-USB case above.

Open either in any serial terminal once connected.

## Existing commands

| Command | Does |
|---|---|
| `help` | Lists every registered command and its help text (built in, registered by `shell_init()`) |
| `status` | Prints the board name, uptime and why it last restarted (`watchdog`, `software`, `power-on`, `brownout`, `reset pin`, ...; #101), with the raw reset flags |
| `dfu` | Only on boards with `HELM_HAS_ROM_BOOTLOADER_JUMP` set (`matek_h743`, `afroflight32`) — reboots into the chip's ROM bootloader (USB DFU on matek_h743, plain UART/AN3155 on afroflight32), ready for `pio run -t upload` with no manual BOOT0-strap needed |
| `reboot` | Plain system reset ([#69](https://github.com/heimdall-suite/heimdall-helm/issues/69)). Applies params marked reboot-only (`servo_rate`, `input.*`, `gps.*`, ...) once saved — `param set` prints `(not saved yet: param save, then reboot)` for those. Refused while there are unsaved changes (#149): `param save` or `param revert` first. The USB port disappears during the reset; reconnect afterwards |
| `log start` / `log stop` / `log status` | On boards with `HELM_FEATURE_BLACKBOX` and log storage (`nexus_xr`): starts and stops a blackbox log (#43, [logging.md](architecture/logging.md)), as the switch on `log.record.ch` does; `status` says whether it's logging, what was dropped and how full its buffer got, or why it stopped (`stopped`, `flash full`, ...) |
| `log list` / `log read <n> <offset> <len>` / `log erase` / `log test <kB>` / `log verify <n>` | On boards with `HELM_HAS_SPI_NAND` set (`nexus_xr`): the blackbox flash's logs (#127, [logging.md](architecture/logging.md)). `read`: up to 256 KiB of log `<n>` from `<offset>`, as a `data <offset> <len>` line, that many raw bytes and `end <CRC-32>` (`end bad` if a page read back wrong: ask again); `tools/blackbox/download.py` fetches a whole log with it. All but `list` and `status` refuse while a log is being written. `list`: each log's size, first block and whether it was closed or cut off (by a power loss), and the room left. `erase`: erases every used block (about 3 ms a block); the next log starts at block 0. `test`: writes a log of `<kB>` of test data, timed, and verifies it; pulling the power part-way is the power-loss test. `verify`: reads log `<n>` (0 = oldest) and compares it with `test`'s data, so it only passes on a test log. Each blocks the CLI while it runs |
| `gps setup` | On boards with a GPS port (`matek_h743`). Configures a u-blox M9/M10 for Helm over UBX `CFG-VALSET`: GGA and RMC at 10 Hz, GSV/GSA/GLL/VTG off (a 10 Hz four-system M9N otherwise overflows 115200 baud: `txbuf alloc` in `diag gps`), and the sea motion model. Saves in the module: flash, else battery-backed RAM, and says which. First asks the module what it is (`MON-VER`) and prints it. Needs the module's RX wired to the port's TX (PD8 on port C); the TX pin is only driven while sending |
| `imu calibrate` | Measures gyro bias and level and sets them (#75); `param save` keeps them (#149). The boat must be still and level; takes about 2 s and says why if it refuses. See [sensors.md](architecture/sensors.md#imu-axes-and-calibration) |
| `imu accel 1` / `imu accel 2` | The accelerometer's offset, on the bench, once per board (#173). `1` with the board flat and still; turn it 180° on the same spot; `2` still again. It reports the turn and the offset (`imu.acc.x`/`.y`, mg, chip axes) and sets `imu.calibrated` to 0: run `imu calibrate` next, then `param save`. Each step takes about 2 s. A second round adds what's left, so it can be repeated |
| `mag calibrate start` / `status` / `stop` / `cancel` | Only on boards with `HELM_HAS_EXT_I2C` and saved params (matek_h743, nexus_xr). The compass's hard and soft iron, once per installation (#177). `start`, then turn the module slowly through every direction, each face up and down in turn, for up to 2 minutes; `status` shows the samples, the outliers it left out, the coverage (75 % of 24 sectors needed) with a bit per sector (`cells`), and once there's a fit, its radius and residual (how round, 5 % at most). `stop` fits a general ellipsoid (least squares, outliers more than 25 % off the fitted radius left out) and sets, in the chip's axes, `mag.off.x/y/z` (nT, hard iron), the soft-iron matrix `mag.scale.x/y/z` and `mag.soft.xy/xz/yz` (permille), and `mag.calibrated`. They're in use at once; `param save` keeps them. Refuses with too few samples, a module that wasn't turned enough, a field that isn't the Earth's, or one that bent as the module moved (steel or a cable near). See [sensors.md](architecture/sensors.md#compass-heading). `mag.mount` turns the module's arrow to the bow in 90° steps, as `imu.mount` does |
| `mag level start` / `status` / `stop` / `cancel` | As `mag calibrate`, after it (#180). `start` (refused until calibrated), then turn the module once around, slowly and level, at one spot; `status` shows how much of the turn is done (`turned`, 100 % needed), the circle's centre and radius in the boat's axes, its residual, and how much the vertical part moved (`vertical_ut`, 1.5 at most: tilted, or steel near that spot). `stop` moves `mag.off.*` by the centre left over, so the level heading is right; refused if it isn't a clean circle or the shift is over 10 µT. `param save` keeps it. The radio's wizard runs both |
| `cfg info` / `cfg params` / `cfg set <name> <value>` / `cfg save` / `cfg revert` | Only with `HELM_FEATURE_PARAMS_PERSIST` — the machine-readable interface for the [web configurator](https://github.com/heimdall-suite/heimdall-configurator) (#69). JSON lines, see [Machine interface](#machine-interface-cfg) below |
| `diag pipeline` | Shows the RX→Mapping→Control→Output→Servo chain's final stage output (status + channel values) |
| `diag rx` | Dumps the Input stage's own frame -- status, `last_frame_age_ms`, `frame_loss_count`, all 16 raw channels. Tells "receiver sending frames with its own failsafe bit set" (age stays ~0) apart from "no frames at all" (age keeps growing), which `pipeline`/`mapping` can't: both show the same FAILSAFE fallback either way. With CRSF, a second line once the receiver has sent link statistics (#9): `rssi` per antenna in dBm, `lq` (% of packets heard), `snr` in dB, `ant`, `mode` (ELRS packet-rate index), `pwr` (the radio's power index), then the same for the telemetry link back (`down_*`). `frame_loss_count` counts CRSF frames with a bad CRC. Where Helm answers radio config over CRSF (`nexus_xr`), a third line: `cfg_in`, request chunks from the radio, and `cfg_out`, reply chunks sent ([#76](architecture/radio-config.md)). Both growing while the radio hears nothing: its telemetry downlink |
| `diag mapping` | Dumps the mapping stage's own output directly (issue #34) — status, `pitch_mode` (`OFF`/`LIMIT`/`ACTIVE`, from the channel `pitch.mode.ch` names, CH9 by default), `pitch_target` (raw, from `pitch.target.ch`, CH12 by default; #72), `log_record` (`on`/`off`, or `-` with no channel or in failsafe; from `log.record.ch`, none by default; #43). With `pitch.mode.ch` = 0 (none) the mode is OFF and the target passes through; with `pitch.target.ch` = 0 Pitch has no value and its output uses its own failsafe (#99) |
| `diag control` | Dumps the control stage's own output directly (issue #35) — status, `pitch_active` (`yes`/`no`; `no` in failsafe or when an assigned Pitch channel reads 0, not for `OFF`, which #38 made a raw passthrough), `pitch_output` (placeholder passthrough of `pitch_target`, not real PID math). Same reasoning as `diag mapping`: output.c doesn't touch these fields yet, so this is the only way to confirm the Off/active branches both actually run |
| `diag frame` | Time from the frame clock to the servo registers being written, against its lead time, plus late frames and timer phase, since the last `diag frame` (#78) |
| `diag wedge` | Bench-only: spins a task above the supervisor's priority to prove IWDG actually resets the board (#5) — the board reboots ~250ms after running this |
| `diag wedge <task>` | Bench-only: suspends one task (e.g. `servo`, `rx`) and leaves the rest running (#80). `servo` and `output` must reset the board (`output` since #66, so each output's own failsafe applies instead of no pulses everywhere); other stages fall back to their safe value until a reset |
| `diag telemetry` | Dumps the telemetry table's current state (issue #16) — every field, value/status/age, even before any protocol adapter (#18/#19) exists. A value older than 3 s shows `FAILED` with its last value and real age (#100): every age growing means the gather task has stalled |
| `diag sport` | Only on boards with `HELM_HAS_SPORT_UART` set (`matek_h743`) — poll-marker vs. poll-match counters (issue #18), for telling "receiver isn't polling" apart from "polling, ID never matches" apart from "genuinely working". Also `cfg_in`/`cfg_out`: radio config chunks ([#76](architecture/radio-config.md)) queued from the radio's pushes, and reply chunks sent. `cfg_in` growing but not `cfg_out`: the radio config task isn't answering |
| `diag imu` | Only on boards with `HELM_HAS_IMU` set (`matek_h743`, `afroflight32`) — dumps the IMU sample queue's status + values, real chip reads as of #26/#27, plus the calibration, gyro bias and the chip's temperature (`temp_mdegc`, thousandths of a degree), the accelerometer offset (#173), the measured sample rate, and `config_lost`: how often the chip was found no longer configured and started again, with the two config registers it read the last time (#175; ICM42688P: `PWR_MGMT0`, `GYRO_CONFIG0`, expected `0x0F 0x04`) |
| `diag heap` | The FreeRTOS heap: `total`, `free`, `min_ever` in bytes (#163). Every task, queue and mutex comes from it at start-up, and a shortfall halts the board before the CLI runs (afroflight32 hit this, #164), so check it after adding any. `min_ever` equal to `free` means nothing allocated after start-up. 2026-12-14: afroflight32 1784 of 10240 free, matek_h743 44720 and nexus_xr 47760 of 65536 |
| `diag temp` | Every temperature the board reads, in °C: `cpu` (the MCU's own sensor, `HELM_HAS_CPU_TEMP`: factory-calibrated on matek_h743 and nexus_xr; on afroflight32 the F103 has no calibration, so it uses the datasheet's typical line and can be tens of degrees off on another chip, #22), `imu` and `baro` (each chip's own). `-` where a board has no such sensor or it has FAILED. All are chip temperatures: warmer than the board and much warmer than the air. On the matek_h743 bench, indoors, around 40/37/38 °C; nexus_xr on USB, its receiver powered, cpu about 5 °C above imu (47/42 °C). All three on one desk, 2026-12-14: cpu/imu/baro 30.0/27.4/29.2 (matek_h743), 45.0/39.8/- (nexus_xr), 33.6/31.3/29.0 (afroflight32), so this Naze32's typical line lands within a few degrees |
| `diag tasks` | On boards with FreeRTOS run-time stats (`configGENERATE_RUN_TIME_STATS`: `matek_h743`, `nexus_xr`). Waits one second, then shows how much of it the CPU was `awake` and `asleep` (the idle hook's WFI), and each task's share, busiest first, with its priority and unused stack in bytes. Counted in CPU cycles; the counter stops in sleep, which is what makes `asleep` measurable. Interrupts count towards the task they interrupted, mostly `IDLE`. On nexus_xr, with the IMU, attitude and servo frames running but no receiver link: about 2 % awake. The awake share alone is also the `sys.awake` field, in `cfg stream`'s telem line and `diag telemetry` (`sys_awake_pct`), measured once a second |
| `diag flash` | Only on boards with `HELM_HAS_SPI_NAND` set (`nexus_xr`): the flash chip's JEDEC ID and size, its bad blocks (from the factory and retired since), the logs, the room left, the bytes dropped because it was full, and how long the mount took. Mounts the chip the first time it's used (about 0.2 s) |
| `diag clock` | Only on boards with `HELM_HAS_HSE_MEASUREMENT` set (`nexus_xr`): the crystal (HSE) as measured at boot against the internal 16 MHz oscillator (`hse_khz`), which one the board runs on (`source`), and the core clock. The firmware only uses an 8 MHz crystal; anything else, or none, leaves it on HSI with the same clock speeds but less precise, and USB may be unreliable. The first check on a board whose crystal isn't confirmed |
| `diag baro` | Only on boards with `HELM_HAS_BARO` set (`matek_h743`, `afroflight32`) — dumps the baro sample queue's status + pressure/temperature, real chip reads as of #23 |
| `diag gps` | Only on boards with `HELM_HAS_GPS_UART_TRANSPORT` set (`matek_h743`) — bytes received vs. valid (checksum-passing) NMEA sentences, the UTC date and time once RMC is valid, then each sentence ID (talker and type, e.g. `GNGGA`, `GPGSV`) with its count and average rate (GGA's rate is the module's update rate; GP/GL/GA/GB are GPS/GLONASS/Galileo/BeiDou), and the module's last `TXT` texts (make and firmware at power-on; u-blox's `txbuf alloc` means its output overflows the baud rate), for telling "module not talking" apart from "talking but no fix" on a bench with no sky view. `dropped` counts bytes lost to a full receive ring and should stay 0. The fix itself shows up in `diag telemetry`'s `gps_*` fields (`FAILED` until there is one) |
| `diag i2c` | Only on boards with `HELM_HAS_EXT_I2C` set (`matek_h743`) — every 7-bit address that answers on `mag.port`'s I2C bus (port H by default), with its register 0x00, which is many chips' ID. For identifying a module before a driver claims it: the Holybro M9N's compass shows as `i2c ext: 0x0E answers, reg 0x00 = 0x10`, an IST8310 (#57). Takes turns on the bus with the mag task, so it's safe while the compass runs |
| `diag mag` | Only on boards with `HELM_HAS_EXT_I2C` set (`matek_h743`) — the compass field in µT, in the chip's own axes, and its total; then `bound` (`mag.source` is direct, on a port and chip this board runs), the chip's address, `reads_ok` (about 50 a second), `misses`, and `found` (1 normally, more after a module was unplugged and found again). The total should be the Earth's field, about 50 µT here, but reads higher until the compass is calibrated: magnets and steel near it add to every axis (#57). Last, `calibrated` and `heading_deg`: magnetic, 0–360°, from the calibrated field and the module alone, right while it's level (heel swings it, as any magnetic compass); `-` until calibrated (#177) |
| `param list` / `param show <name>` / `param set <name> <value>` / `param save` / `param revert` / `param status` | Only on boards with `HELM_FEATURE_PARAMS_PERSIST` set (every board: `matek_h743`, `afroflight32`, `nexus_xr` — see `lib/params/`, issue #32) — generic get/set/enumerate over the persisted-param store. **Set then save** ([#149](https://github.com/heimdall-suite/heimdall-helm/issues/149)): `param set` changes the value in RAM, and a live setting takes effect at once; `param save` writes every pending change to flash, whoever made it (`param`, `cfg`, `imu calibrate`, a radio); `param revert` drops them all and reads the saved values back; `param status` says whether there are any, as does the end of `param list`. A reboot without a save loses them, so `reboot` refuses until you save or revert. `test_counter` (throwaway proof, issue #32), `input_mode` (real: `lib/rx/rx.c`'s runtime SBUS/CRSF pick, `0`/`1`, issue #10), and `servo_rate` (real: `lib/servo/servo.c`'s PWM frame rate, `0`=50Hz/`1`=250Hz/`3`=333Hz (`2` deliberately unassigned), issue #31 — one setting for every output slot, since period is a per-timer property shared across every channel on it; put servos with different rate ceilings on different timer groups if they need to run at different rates) all take effect on next boot only, not live. `input_mode`/`servo_rate` are read once at their module's own container-start; the 32 `out<N>.min`/`.center`/`.max`/`.reversed` params ([![done #39](https://img.shields.io/badge/done-%2339-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/39), `N` = the output's 0-based slot index, not the physical silkscreen label; their defaults, 1000/1500/2000 µs and not reversed, are in `params.c`'s table only, #106) are the exception: `output.c` reloads them from the param store every 20ms tick, so a `param set` here takes effect immediately, no reboot needed. They're validated before anything is written (#65, `param_set_output()`): `min`/`center`/`max` must be 500–2500 µs (the AGFRC B24CLM's electrical range; standard Futaba fits inside, Futaba SR/UR modes are unsupported) and keep `min ≤ center ≤ max` for that slot, and `reversed` must be 0/1 — otherwise the CLI prints `REJECTED -- <reason>` and nothing changes. Moving a whole range past its old values takes the right order (e.g. raise `max` before `center`). These limits protect the electronics only; set each slot's own `min`/`max` to the linkage's real mechanical travel. They only affect **function-fed** slots (e.g. Pitch): a passthrough slot ignores `min`/`center`/`max`/`reversed` entirely, and its endpoints/reverse belong in the transmitter (see [receiver-to-servo.md](architecture/receiver-to-servo.md)). `servo_rate` above 50 Hz is for digital servos only — analog servos (e.g. older Futaba) can overheat or misbehave at 250/333 Hz, and the rate is shared by every slot on a timer. A radio can set them too, over CRSF or S.Port ([radio config protocol](architecture/radio-config.md), #76), through the same checks. Routing is params too since #72: `out<N>.src` (`0`=off, `1`-`16`=CH1-CH16, `32`=Pitch) and `pitch.mode.ch`/`pitch.target.ch`/`log.record.ch` (`0`=none, `1`-`16`), all reboot-only. Failsafe per output since #66, live: `out<N>.fs` (`0`=hold (default), `1`=no pulses, `2`=value) and `out<N>.fs_value` (µs). A throttle must be `2`, at its idle position. Adding a param keeps saved settings (the flash record stores its own count, #72); remaining consumers (PID gains) build on this same interface |

## Machine interface (`cfg`)

A stable, machine-readable interface for clients (the web configurator),
added by [#69](https://github.com/heimdall-suite/heimdall-helm/issues/69).
The human `param` output above can change freely; this can't without
bumping `proto`.

- One JSON object per line, CRLF-terminated, and every object has a `"t"` (type) field.
- The shell echoes typed input, so **ignore every line that doesn't start with `{`**.
- Send commands terminated with a single `
`.
- **Validation lives in the firmware.** A client may pre-check using the
  metadata, but the board's own `status`/`code` is final. `param set`,
  `cfg set` and the radio's `SetValue` (#76) all end up in the same validated
  setters in `lib/params`, which return one shared `ParamResult`, so they
  accept and reject exactly the same values.
- **Set then save** (proto 2, [#149](https://github.com/heimdall-suite/heimdall-helm/issues/149)):
  `cfg set` changes RAM only. `cfg save` writes every pending change, also
  those made over the CLI or a radio; `cfg revert` drops them. Replies
  carry `unsaved`, so a client can show it. `reboot` is refused while
  anything is unsaved.

**`cfg info`** → one line:

```json
{"t":"info","proto":2,"board":"matek_h743","fw":"3a61cd7","reset":"software","servos":8,"uart":"abcdefg","i2c":"hi",
 "slots":[{"i":0,"label":"S3","src":"ch1"},{"i":1,"label":"S4","src":"pitch"}, ...],"stream":["rc","out","telem"],"unsaved":false}
```

| Field | Meaning |
|---|---|
| `proto` | Version of this interface; bumped on any change a client would have to know about |
| `fw` | `git describe --always --dirty` at build time (`scripts/add_version.py`) |
| `servos` | `HELM_SERVO_COUNT`. Only `out0`..`out<servos-1>` exist physically; the param table always has 8 |
| `uart` / `i2c` | Port letters this board has for each transport (valid `.port` values) |
| `slots` | Per output slot: silkscreen `label` and `src` — `chN` (1-based passthrough channel) or a function name (`pitch`). Trim/reverse only affect function-fed slots |
| `actions` | `<target>.<action>` this board can run as `cfg <target> <action>` ([Actions](#actions), below): `imu.calibrate` on boards with an IMU. Missing when there are none, and on older firmware |
| `stream` | Groups `cfg stream` can send (#71, below). Missing on older firmware: no live values there |
| `unsaved` | `true` while some setting has been set but not saved, by any writer (#149) |

**`cfg params`** → one `param` line per param, then `{"t":"end","n":47}`:

```json
{"t":"param","name":"out1.center","kind":"number","value":1500,"default":1500,"min":500,"max":2500,"unit":"us","apply":"live"}
{"t":"param","name":"servo_rate","kind":"enum","value":0,"default":0,"choices":[[0,"50 Hz"],[1,"250 Hz"],[3,"333 Hz"]],"apply":"reboot"}
{"t":"param","name":"gps.port","kind":"port","value":"c","default":"c","transport":"uart","apply":"reboot"}
```

| Field | Meaning |
|---|---|
| `kind` | `number` (has `min`/`max`; may be negative when `min` is, #75), `bool` (0/1), `enum` (has `choices`: `[value, label]` pairs), `port` (value is a letter or `"none"`; has `transport`, matching `info`'s `uart`/`i2c`) |
| `unit` | Present only when there is one: `us`, `mdps` (m°/s), `cdeg` (1/100°), `ms`, `Hz`, `mg`, `dps`, `nT` (1/1000 µT), `permille` (1/1000) |
| `apply` | `live` (takes effect immediately) or `reboot` (`cfg save`, then `reboot`) |
| `hidden` | `true` for legacy/test/not-yet-consumed params (`test_counter`, `input_mode`) — don't show by default |

**`cfg set <name> <value>`** → one line. `value` is always what is set *now* (unchanged on failure); `unsaved` as in `info`:

```json
{"t":"set","name":"out1.center","status":"ok","value":1520,"unsaved":true}
{"t":"set","name":"out1.center","status":"rejected","code":"range","min":500,"max":2500,"value":1520,"unsaved":true}
{"t":"set","name":"servo_rate","status":"rejected","code":"choice","value":0,"unsaved":false}
{"t":"set","name":"nosuch","status":"not_found","code":"unknown_param"}
```

**`cfg save`** → `{"t":"save","status":"ok","unsaved":false}`. Writes
every pending change to flash in one write; with nothing pending it
writes nothing and answers ok. Blocks the CLI for about a second on
matek_h743 (#97), like calibrate. On `flash_write` the changes stay in
RAM, `unsaved` stays `true`, and a later save can try again.

**`cfg revert`** → `{"t":"revert","status":"ok","unsaved":false}`. Reads
the saved values back, dropping every pending change. Live settings
follow at once; reboot-only ones were never applied.

Either can answer `busy` while another save or revert runs.

Anything else → `{"t":"error","status":"not_found","code":"unknown_command"}`.

### Live values

Added by [#71](https://github.com/heimdall-suite/heimdall-helm/issues/71)
for the configurator's live views (receiver channels, output pulses,
telemetry). Lines go out from the CLI task between commands
(`lib/cli/cfg_live.c`), so a reply never has a stream line inside it, but
stream lines can come between a command and its reply: **match a reply
by its `t`, and route `rc`/`out`/`telem` lines elsewhere**.

**`cfg mode`** → `{"t":"mode","status":"ok"}`. Turns the shell's echo off
until the session lapses (below). Send it first.

**`cfg fields`** → one `field` line per live value, in display order, then
`{"t":"end","n":15}` (matek_h743):

```json
{"t":"field","name":"batt.v","group":"battery","unit":"V","dp":2}
{"t":"field","name":"gps.date","group":"gps","kind":"date"}
{"t":"field","name":"pitch.mode","group":"pitch","kind":"enum","choices":[[0,"OFF"],[1,"LIMIT"],[2,"ACTIVE"]]}
```

| Field | Meaning |
|---|---|
| `name` | Key in a `telem` line, and the client's translation key. Only what this board has: matek_h743 lists battery, GPS, baro, temperatures; afroflight32 baro and temperatures. Boards with an external I2C port (matek_h743, nexus_xr) list the compass as group `mag`: `mag.x`/`.y`/`.z` in the chip's axes and `mag.total`, in µT, raw (uncalibrated), null while no compass is found; and `mag.heading` in degrees (as `diag mag`'s `heading_deg`, #177), null while there's no heading |
| `group` | Which card the client shows it on |
| `kind` | Absent for a plain number. `enum` (has `choices`, like `cfg params`), `date` (`yymmdd`), `time` (`hhmmss`, UTC) |
| `unit` | Absent when there is none: `V`, `A`, `deg`, `m`, `m/s`, `Pa`, `degC`, `s` |
| `dp` | Decimals the value is sent with; absent for 0 |

The list is `kFields` in `lib/cli/cfg_live.c`: a new value is one row
there, and the configurator shows it without a release of its own.

**`cfg stream <group>[,<group>...] <hz>`** sets those groups to `hz`
(clamped to 1..25; `0` stops them; groups not named keep their rate).
**`cfg stream off`** stops all. → the rates now running:

```json
{"t":"stream","status":"ok","rates":{"rc":20,"out":20,"telem":2}}
{"t":"stream","status":"rejected","code":"unknown_group","group":"link"}
{"t":"stream","status":"rejected","code":"format"}
```

Then, at those rates:

```json
{"t":"rc","ch":[992,992,172,1811,992,992,992,992,1811,992,992,1240,992,992,992,992],"fs":0,"lost":3,"age":4,"frames":15210}
{"t":"out","us":[1500,1652,1500,1500,1500,1500,1500,1500]}
{"t":"telem","batt.v":12.61,"batt.a":1.4,"gps.lat":null,"gps.sats":4,"temp.baro":null,"pitch.mode":1,"sys.up":312}
```

| Line | Fields |
|---|---|
| `rc` | `ch`: 16 raw channels (172/992/1811 = -100/0/+100 %, `RX_CHANNEL_RAW_*`). `fs`: 1 in failsafe. `lost`: frames lost since boot. `age`: ms since the last frame (from boot, before the first). `frames`: well-formed frames since boot; `0` = no receiver has sent anything yet, as opposed to one that went quiet. Like `diag rx`, `fs` with a low `age` is the receiver's own failsafe; a growing `age` is no frames at all |
| `out` | The pulse each output gets, in µs, as the servo stage wrote it (`diag pipeline`); `0` = no pulses. `servos` entries |
| `telem` | Every `cfg fields` name. `null` when there is no value (failed sensor, no GPS fix) — never a made-up 0 |

**`cfg ping`** → `{"t":"pong"}`.

**The session lapses 2 s after the last `cfg` command** (any of them,
`ping` included): every rate drops to 0 and the echo comes back. So a
closed tab or a pulled cable can't leave the board streaming. A client
pings about once a second while it streams.

Bandwidth: afroflight32's CLI is a 115200 baud UART (~11 KB/s). rc and out
at 20 Hz plus telem at 5 Hz is under half of that.

### Actions

Things a client can ask the board to do, other than setting a param.
`cfg info`'s `actions` lists the ones this board has.

**`cfg imu calibrate`** → `{"t":"calibrate","target":"imu","status":"ok"}`.
`imu calibrate` for a client: measures gyro bias and level and sets them
(the six `imu.gyro.*`/`imu.level.*` params and `imu.calibrated`, which take
effect at once; read them again with `cfg params`). Like any set, they
need `cfg save` to survive a reboot; the reply carries `unsaved`. The boat must be still
and level. It blocks the CLI for about 2 s, so stream lines pause and
other commands wait; the keepalive restarts when it answers. When it
doesn't succeed, `code` says why:

| `code` | `status` | Meaning |
|---|---|---|
| `moving` | rejected | The boat moved during the measurement: try again, still |
| `tilted` | rejected | More than 30° from upright |
| `no_data` | failed | No IMU samples (chip failed, or another calibration running) |
| `bad_reading` | failed | A gyro bias or gravity no working chip has |
| `not_saved` | failed | Measured, but a save was running: nothing set, try again |
| `no_first_step` / `not_turned` | rejected | Only from `imu accel` (#173), which has no `cfg` action yet |

### Status and codes

Every action reply has two levels, like an HTTP status plus a problem
code. `status` is the class a client handles generically. `code` (present
whenever `status` isn't `ok`) is the exact reason, and doubles as the
client's i18n key. There's no English text on this interface: the client
localizes the code. The human `param set` prints the same result as text.

| `status` | Meaning | Client should |
|---|---|---|
| `ok` | Done | Show success |
| `rejected` | Understood, but the value isn't allowed — nothing written | Show the reason at the field |
| `not_found` | No such param/command | Suspect a client/firmware version mismatch |
| `failed` | The board couldn't do it: a save was running (`busy`), or a save's flash write failed | Show a board-level error |

| `code` | # | `status` | Extra fields |
|---|---|---|---|
| `range` | 1 | rejected | `min`, `max` |
| `order` | 2 | rejected | — (`out<N>.*`: would break min ≤ center ≤ max) |
| `bool` | 3 | rejected | — |
| `choice` | 4 | rejected | — (choices are in `cfg params`) |
| `format` | 5 | rejected | — (unparseable number / port letter) |
| `port_missing` | 6 | rejected | — (compare `cfg info`'s `uart`/`i2c`) |
| `port_claimed` | 7 | rejected | — |
| `unknown_param` | 8 | not_found | — |
| `flash_write` | 9 | failed | — (`cfg save` only: changes stay unsaved) |
| `busy` | 10 | failed | — (a save or revert is running: try again) |
| `unknown_command` | — | not_found | — (`cfg` only, not a param result) |
| `unknown_group` | — | rejected | `group` (`cfg stream` only) |
| `moving` / `tilted` / `no_data` / `bad_reading` / `not_saved` | — | see [Actions](#actions) | — (`cfg imu calibrate` only) |

`#` is the `ParamResult` enum value (`lib/params/params.h`), append-only
like `ParamId`. Binary transports (S.Port/CRSF param CRUD, future) send
that number; text transports send the code string.

Metadata lives in `g_paramDefs` (`lib/params/params.c`, `P_NUM`/`P_BOOL`/`P_ENUM`/`P_PORT` macros). A new param
gets its kind, limits and apply flag there, and the firmware and every client pick them up from that one place.

## Adding a command

**A real operational command** (something a normal flight-line workflow
needs, like `status`/`dfu`) lives in `lib/cli/cli.c`, following
`cmd_status`/`cmd_dfu`'s shape:

```c
static void cmd_mycommand(const char *args) {
    /* args is "" if the user typed no arguments */
    shell_print("hello from mycommand\r\n");
}
```

Then register it in `cli_task()`, alongside the existing commands:

```c
if (!shell_register("mycommand", "one-line help text", cmd_mycommand)) {
    shell_print("WARNING: command table full, \"mycommand\" NOT registered\r\n");
}
```

`SHELL_MAX_COMMANDS` (`lib/shell/shell.h`) caps the table at 16 — raise it
there if a project ever needs more. Always check `shell_register()`'s
return value; a silently dropped command is exactly the bug this
bounds-checked shape was chosen to avoid (see that function's own header
comment).

**A bring-up/bench-only diagnostic** (inspection like `pipeline`, or
hazardous like `wedge`) does NOT get its own top-level `shell_register()`
call. Add a subcommand to `lib/diag/diag.c`'s `diag_dispatch()` instead —
a `static void diag_mything(void)` plus one more `strcmp` branch — and
list it in this file's command table above. This keeps the 16-slot table
for commands a real workflow needs, and keeps every hazardous/inspection-
only action grep-able in one file rather than scattered across the
top-level namespace.
