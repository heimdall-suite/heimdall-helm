# heimdall-helm

Flight-controller-class firmware for boats, part of the
[Heimdall Suite](../heimdall-kickoff.md).

Brings the flight-controller approach — pluggable sensor drivers, a
parameter system, data logging, and an active control loop driving
actuators — to boats, a category that doesn't really exist on the generic
RC TX/RX market today, where sensor/telemetry ecosystems are locked per
radio vendor (FrSky S.Port, Futaba SBUS2/FBUS, HoTT, Jeti EX).

Originally named `heimdall-nexus`; renamed to avoid colliding with the
RadioMaster Nexus-XR (a real product, unrelated to this project — a
flybarless-helicopter flight-controller board: STM32F722 + ICM42688P +
onboard dual-SX1281 ExpressLRS receiver, not a transmitter). Nexus-XR is
the preferred target hardware for this firmware to eventually run on, but
multiple board targets stay in scope.

## Four core features

1. **Sensor abstraction** — any sensor (I2C/UART/etc.), not tied to one
   radio vendor's proprietary telemetry protocol
2. **Data logging** — blackbox-style, for post-sail tuning and debugging
3. **Parameter system** — runtime-adjustable, persisted
4. **Control loop** — actively drives control surfaces (rudder, throttle,
   trim, thrusters, etc.)

## Hardware — three targets, supported from the start

| Target (`platformio.ini` env) | MCU | Status |
|---|---|---|
| `matek_h743` | STM32H743 (Cortex-M7, dual-precision FPU) | [![bench-verified #7](https://img.shields.io/badge/bench--verified-%237-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/7) bring-up chain <br />[![bench-verified #31](https://img.shields.io/badge/bench--verified-%2331-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/31) servo/output <br />flashed over USB DFU |
| `afroflight32` | STM32F103 (Cortex-M3, no FPU) | [![bench-verified #13](https://img.shields.io/badge/bench--verified-%2313-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/13) bring-up chain <br />[![bench-verified #28](https://img.shields.io/badge/bench--verified-%2328-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/28) DFU <br />flashed over its UART ROM bootloader, deliberately reduced feature set (20KB RAM) |
| `nexus_xr` | STM32F722 (Cortex-M7, single-precision FPU) | [![bench-verified #125](https://img.shields.io/badge/bench--verified-%23125-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/125) bring-up chain, 2026-12-03 ([.docs/hardware.md](.docs/hardware.md)) <br />flashed over USB DFU, pin map from the reference design; not yet in a boat |

See [boards/](boards/) for the per-target wiring/clock config/feature
flags themselves.

## Features

Which subsystem is real (a bench-confirmed driver, not the
stub fallback) on which target — same data as
[.docs/hardware.md](.docs/hardware.md)'s feature matrix, kept here too
for a quick glance without leaving this page. Badge color: green =
closed issue, bench-verified on real hardware; yellow = code merged to
`main` but the issue stays open pending bench-verification (this repo's
convention, see Status below); blue = open issue, no code yet; grey =
not applicable / blocked on hardware.

| Feature | `afroflight32` | `matek_h743` | `nexus_xr` |
|---|---|---|---|
| Control: attitude estimation (pitch + roll) | [![pending verify #169](https://img.shields.io/badge/pending_verify-%23169-yellow)](https://github.com/heimdall-suite/heimdall-helm/issues/169) <br />(builds, not yet run; MPU6500 FIFO at 500 Hz) | [![pending verify #49](https://img.shields.io/badge/pending_verify-%2349-yellow)](https://github.com/heimdall-suite/heimdall-helm/issues/49) <br />(builds, not yet run) | [![pending verify #49](https://img.shields.io/badge/pending_verify-%2349-yellow)](https://github.com/heimdall-suite/heimdall-helm/issues/49) <br />(runs; tilt and radio not yet checked) |
| Control: Pitch mode plumbing (placeholder passthrough) | [![done #35](https://img.shields.io/badge/done-%2335-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/35)&nbsp;[![done #38](https://img.shields.io/badge/done-%2338-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/38) | [![done #35](https://img.shields.io/badge/done-%2335-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/35)&nbsp;[![done #38](https://img.shields.io/badge/done-%2338-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/38) | [![done #35](https://img.shields.io/badge/done-%2335-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/35)&nbsp;[![done #38](https://img.shields.io/badge/done-%2338-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/38) <br />(FM on the radio follows CH9/CH12) |
| Control: Pitch real PID/attitude-hold | [![planned #50](https://img.shields.io/badge/planned-%2350-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/50) | [![planned #50](https://img.shields.io/badge/planned-%2350-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/50) | [![planned #50](https://img.shields.io/badge/planned-%2350-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/50) |
| Control: Roll hold (new axis, architecture TBD) | [![planned #51](https://img.shields.io/badge/planned-%2351-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/51) | [![planned #51](https://img.shields.io/badge/planned-%2351-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/51) | [![planned #51](https://img.shields.io/badge/planned-%2351-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/51) |
| Core: CLI | [![done #13](https://img.shields.io/badge/done-%2313-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/13) | [![done #1](https://img.shields.io/badge/done-%231-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/1) | [![done #125](https://img.shields.io/badge/done-%23125-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/125) <br />(USB CDC) |
| Core: IWDG crash safety | [![done #11](https://img.shields.io/badge/done-%2311-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/11) | [![done #5](https://img.shields.io/badge/done-%235-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/5) | [![done #125](https://img.shields.io/badge/done-%23125-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/125) <br />(held off over the flash erase, #128) |
| Core: params persistence (generic store) | [![done #32](https://img.shields.io/badge/done-%2332-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/32) | [![done #32](https://img.shields.io/badge/done-%2332-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/32) | [![done #128](https://img.shields.io/badge/done-%23128-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/128) <br />(flash sector 7) |
| Core: ROM bootloader `dfu` jump | [![done #28](https://img.shields.io/badge/done-%2328-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/28) <br />(UART/AN3155) | [![done #1](https://img.shields.io/badge/done-%231-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/1)/[![#3](https://img.shields.io/badge/done-%233-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/3) <br />(USB DFU) | [![done #125](https://img.shields.io/badge/done-%23125-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/125) <br />(USB DFU, 0483:df11) |
| Logging: blackbox | [![planned #45](https://img.shields.io/badge/planned-%2345-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/45) <br />(SPI NOR, storage backend not started) | [![planned #44](https://img.shields.io/badge/planned-%2344-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/44) <br />(SD card, storage backend not started) | [![done #43](https://img.shields.io/badge/done-%2343-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/43) <br />(raw IMU at 4 kHz and state per servo frame to the W25N02KV, #127; bench-tested: `log start`/`stop`, the switch, the radio sensors) |
| Mapping: function/input | [![done #34](https://img.shields.io/badge/done-%2334-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/34) | [![done #34](https://img.shields.io/badge/done-%2334-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/34) | [![done #34](https://img.shields.io/badge/done-%2334-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/34) |
| Output: mapping (failsafe/reverse/endpoint) | [![done #36](https://img.shields.io/badge/done-%2336-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/36)&nbsp;[![done #37](https://img.shields.io/badge/done-%2337-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/37) | [![done #36](https://img.shields.io/badge/done-%2336-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/36)&nbsp;[![done #37](https://img.shields.io/badge/done-%2337-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/37) | [![done #36](https://img.shields.io/badge/done-%2336-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/36)&nbsp;[![done #37](https://img.shields.io/badge/done-%2337-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/37) <br />(failsafe pulses seen on a logic analyser) |
| Output: params-backed trim | [![done #39](https://img.shields.io/badge/done-%2339-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/39) | [![done #39](https://img.shields.io/badge/done-%2339-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/39) | ![supported](https://img.shields.io/badge/supported-yellow) <br />(shared code, not yet tested on this board) |
| Peripheral: GPS — NMEA 0183 decode | ![not ported](https://img.shields.io/badge/not_ported-lightgrey) | [![pending verify #40](https://img.shields.io/badge/pending_verify-%2340-yellow)](https://github.com/heimdall-suite/heimdall-helm/issues/40) | [![pending verify #40](https://img.shields.io/badge/pending_verify-%2340-yellow)](https://github.com/heimdall-suite/heimdall-helm/issues/40) <br />(port B; NMEA from a NEO-M9N on the bench, no fix yet indoors) |
| Peripheral: magnetometer | ![not ported](https://img.shields.io/badge/not_ported-lightgrey) | [![done #57](https://img.shields.io/badge/done-%2357-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/57) <br />(IST8310, raw &micro;T; calibration not started) | [![done #57](https://img.shields.io/badge/done-%2357-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/57) <br />(IST8310 on port C, raw &micro;T; calibration not started) |
| RX: CRSF decode | [![planned #29](https://img.shields.io/badge/planned-%2329-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/29) <br />(port A, instead of SBUS) | [![pending verify #9](https://img.shields.io/badge/pending_verify-%239-yellow)](https://github.com/heimdall-suite/heimdall-helm/issues/9) <br />(any of ports A, D, E, G; not yet tested with a receiver) | [![pending verify #9](https://img.shields.io/badge/pending_verify-%239-yellow)](https://github.com/heimdall-suite/heimdall-helm/issues/9) <br />(built-in ELRS receiver; bench-tested with a GX15, failsafe included) |
| RX: SBUS decode | [![planned #29](https://img.shields.io/badge/planned-%2329-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/29) <br />(stub today) | [![done #8](https://img.shields.io/badge/done-%238-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/8) | ![not ported](https://img.shields.io/badge/not_ported-lightgrey) <br />(not enabled; the built-in receiver is CRSF) |
| Sensor: barometer | [![done #23](https://img.shields.io/badge/done-%2323-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/23) <br />(BMP280) | [![done #23](https://img.shields.io/badge/done-%2323-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/23) <br />(DPS310) | ![not ported](https://img.shields.io/badge/not_ported-lightgrey) <br />(SPL06-001: no driver yet) |
| Sensor: battery voltage/current sense | ![not ported](https://img.shields.io/badge/not_ported-lightgrey) <br />(no PDB equivalent documented) | [![pending verify #24](https://img.shields.io/badge/pending_verify-%2324-yellow)](https://github.com/heimdall-suite/heimdall-helm/issues/24) | [![done #131](https://img.shields.io/badge/done-%23131-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/131) <br />(BEC, EXT-V, BUS voltages; no current sensor) |
| Sensor: IMU | [![done #27](https://img.shields.io/badge/done-%2327-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/27) <br />(MPU6500) | [![done #26](https://img.shields.io/badge/done-%2326-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/26) <br />(ICM42688P) | [![done #125](https://img.shields.io/badge/done-%23125-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/125) <br />(ICM42688P, orientation confirmed #129) |
| Servo: real PWM driver | [![done #31](https://img.shields.io/badge/done-%2331-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/31) | [![done #31](https://img.shields.io/badge/done-%2331-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/31) | [![done #125](https://img.shields.io/badge/done-%23125-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/125) <br />(S1-S3, TAIL on a logic analyser; ESC and a real servo not yet tried) |
| Telemetry: core (table + gather task) | [![done #16](https://img.shields.io/badge/done-%2316-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/16) <br />(compiles, no S.Port UART to put it on yet) | [![done #16](https://img.shields.io/badge/done-%2316-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/16) | [![done #16](https://img.shields.io/badge/done-%2316-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/16) |
| Telemetry: CRSF adapter | [![planned #19](https://img.shields.io/badge/planned-%2319-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/19) | [![planned #19](https://img.shields.io/badge/planned-%2319-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/19) | [![pending verify #19](https://img.shields.io/badge/pending_verify-%2319-yellow)](https://github.com/heimdall-suite/heimdall-helm/issues/19) <br />(flight mode, battery, attitude, GPS; FM and RxBt seen on a GX15) |
| Telemetry: S.Port adapter | [![planned #30](https://img.shields.io/badge/planned-%2330-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/30)/[![planned #46](https://img.shields.io/badge/planned-%2346-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/46) | [![pending verify #42](https://img.shields.io/badge/pending_verify-%2342-yellow)](https://github.com/heimdall-suite/heimdall-helm/issues/42) <br />(poll + Lua-push trim writes) | ![not ported](https://img.shields.io/badge/not_ported-lightgrey) <br />(the built-in receiver talks CRSF) |

See [.docs/hardware.md](.docs/hardware.md) for the same matrix alongside
per-board MCU/RAM/flash specs, and [.docs/cli.md](.docs/cli.md) for the
CLI's own, more granular flag-level table.

## Repo structure (multi-target from the start)

- `boards/<target>/` — thin per-board layer: `board.c`/`board.h` (clock
  config, `board_init()`, buses), `board_features.h` (capability flags,
  output labels, default ports), `board_servo.h` (servo pins and timers),
  `board_hal.h` (the chip's HAL header), `FreeRTOSConfig.h`. Adding a
  target means adding a folder here and an env in `platformio.ini`; the
  shared code has no per-chip branches for board facts (#105).
- `lib/` — chip/protocol-based drivers and hardware-independent logic,
  shared across every board that needs them (see [lib/README.md](lib/README.md)
  for why this is chip-based, not board-based — the axis
  `aoa-boat-controller` got wrong).
- `src/main.c` — single composition root for every board: `board_init()`,
  register modules (gated on `board_features.h`), start the scheduler.
- `vendor/freertos-kernel/` — vendored FreeRTOS-Kernel (Cortex-M3 and
  Cortex-M7 ports, both in use).

## Docs

- [.docs/hardware.md](.docs/hardware.md) — target boards, open hardware
  questions
- [.docs/cli.md](.docs/cli.md) — the USB-serial CLI: how it's wired, which
  boards have it, existing commands, how to add one
- [.docs/architecture/](.docs/architecture/) — architecture docs, split
  into one page per chain (receiver-to-servo, control loops, sensors,
  telemetry, logging, ports); start at
  [.docs/architecture/README.md](.docs/architecture/README.md)
- [.agents/AGENTS.md](.agents/AGENTS.md) / [CLAUDE.md](CLAUDE.md) —
  instructions for AI coding agents working in this repo

## Status

Built from scratch, not forked from `aoa-boat-controller` (an existing,
narrower AoA/trim-tab-only project on the same two boards) — that project's
"things just run in the loop" growing pains are exactly what this repo's
architecture is meant to avoid, designed in up front instead of retrofitted.

Toolchain decided: **PlatformIO, `framework = stm32cube`** (raw HAL/LL, no
Arduino) **+ FreeRTOS** (vendored under [vendor/freertos-kernel](vendor/freertos-kernel),
preemptive scheduling for real fault isolation between modules — see that
folder's README for why it's vendored rather than a submodule or registry
package).

Bring-up and multi-target structure milestone: `matek_h743` and
`afroflight32` both build and link cleanly (real clock config from each
board's own bench-confirmed HSE/PLL values). `nexus_xr` came later
(#125): it builds from the reference design's pin map and runs on the
bench since 2026-12-03 (see [.docs/hardware.md](.docs/hardware.md)'s
bring-up checklist). `matek_h743`
is flashed and bench-verified on real hardware over USB DFU (`pio run -e
matek_h743 -t upload`, no ST-Link/CubeProgrammer needed); `afroflight32`
is flashed and bench-verified too, over its UART ROM bootloader (its CLI
was bench-verified this way in #13, fixing a VTOR + heap-exhaustion bug
in the process).

Past bring-up, the Input→Mapping→Control→Output→Servo chain (issue #7's
original stub) has real logic end to end on both buildable boards, not
just plumbing — each stage its own FreeRTOS task/queue, registered with
a module-liveness supervisor whose lifecycle/fault-isolation model is
now actually designed and implemented, not just sketched (see
[.docs/architecture/module-architecture.md](.docs/architecture/module-architecture.md)).
On `matek_h743`, the
RX stage's SBUS driver does real UART/DMA decode rather than returning
fixed test data: USART6/PC7, DMA with idle-line detection, the STM32H7
hardware RX-invert bit instead of an external inverter — bench-verified
end to end with a real receiver and transmitter, both the explicit SBUS
failsafe bit and the receive-timeout backstop correctly reporting
`FAILSAFE` and recovering back to `OK`. `afroflight32` has no receiver
input yet ([#29](https://github.com/heimdall-suite/heimdall-helm/issues/29)).
CRSF ([#9](https://github.com/heimdall-suite/heimdall-helm/issues/9)) decodes on `matek_h743` (ports A/D/E/G) and
`nexus_xr` (its built-in receiver), not yet tested with a receiver on
either.
Mapping, output mapping (with per-slot failsafe/reverse/endpoint
trim), and the PWM servo driver are shared code that runs
identically on both boards.

Bench-verified on `matek_h743` (2026-10-13, real receiver +
transmitter): params-backed, runtime-settable output trim that survives
a reboot and applies live
([#39](https://github.com/heimdall-suite/heimdall-helm/issues/39)),
pitch mode/target passthrough
([#38](https://github.com/heimdall-suite/heimdall-helm/issues/38)), and
battery voltage reaching the radio over S.Port. S.Port's DIY sensor IDs
mirror `aoa-boat-controller`'s on purpose, so an existing radio setup
reads Helm correctly
([#63](https://github.com/heimdall-suite/heimdall-helm/issues/63)).

Still pending bench-verification (this repo's convention keeps an issue
open until confirmed on real hardware, even once its code has merged):
battery scaling against a multimeter
([#24](https://github.com/heimdall-suite/heimdall-helm/issues/24)), a
real GPS fix — NMEA link itself is confirmed
([#40](https://github.com/heimdall-suite/heimdall-helm/issues/40)/[#41](https://github.com/heimdall-suite/heimdall-helm/issues/41)),
and S.Port bidirectional Lua-push trim writes
([#42](https://github.com/heimdall-suite/heimdall-helm/issues/42)) — all
`matek_h743`-only so far, `afroflight32` parity tracked separately
([#46](https://github.com/heimdall-suite/heimdall-helm/issues/46)). See
[.docs/hardware.md](.docs/hardware.md) for the full feature/board matrix.

Real per-axis control-loop math (PID/attitude hold) is now tracked, not
just described: attitude estimation
([#49](https://github.com/heimdall-suite/heimdall-helm/issues/49)),
real Pitch PID
([#50](https://github.com/heimdall-suite/heimdall-helm/issues/50)), and
Roll hold as a genuinely new axis
([#51](https://github.com/heimdall-suite/heimdall-helm/issues/51),
architecture not yet decided) — informed by real prior-art investigation
on `aoa-boat-controller`, a comparable nitro-engine boat, see those
issues for what ported cleanly and what's boat-specific. That and blackbox logging
([#43](https://github.com/heimdall-suite/heimdall-helm/issues/43)/[#44](https://github.com/heimdall-suite/heimdall-helm/issues/44)/[#45](https://github.com/heimdall-suite/heimdall-helm/issues/45))
are still future work.
