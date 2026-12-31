# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

Cross-tool agent instructions (also valid for Claude Code) live in
[.agents/AGENTS.md](.agents/AGENTS.md) — read that first. This file only
adds Claude-Code-specific notes on top.

## Status

PlatformIO, `framework = stm32cube` (raw HAL/LL, no Arduino) + FreeRTOS.
`matek_h743` (bench board) and `afroflight32` (Naze32) build and run;
`nexus_xr` builds from its reference-design pin map and runs on the
bench since 2026-12-03 (`.docs/hardware.md`'s bring-up checklist). `matek_h743` flashes over USB DFU;
`afroflight32` over its serial ROM bootloader, since its "USB" port is a
USB-serial converter on a UART. Both CLIs have `dfu`, which jumps into
the ROM bootloader, so BOOT0 isn't needed (`.docs/cli.md`).

The Receiver -> Mapping -> Control -> Output -> Servo chain is real on
both boards: each stage a FreeRTOS task with a supervised latest-value
queue, clocked by the servo frame (#78), with per-output failsafe (#66).
SBUS decode on matek_h743 (afroflight32 has no receiver input yet, #29);
CRSF decodes (#9: channels, link statistics); on matek_h743 it runs on
the port `input.port` names (A, D, E or G), not yet tested with a receiver. Routing is per-vehicle configuration since #72:
`out<N>.src` (off / CH1-16 / function) and `<function>.<input>.ch`,
reboot-only -- don't add compile-time channel or slot tables. Output trim
is settable live (#39). S.Port's DIY IDs mirror aoa-boat-controller's
map (#63): check that issue before picking a new S.Port data ID.

Attitude estimation (#49) runs on matek_h743 and nexus_xr: one 3D "up"
vector (`lib/control/attitude.c`, PC-tested) fed every IMU sample by
`attitude_task.c`, settings `att.*`, `diag attitude`, CRSF attitude
telemetry. True pitch while accelerating is #126. Not built yet: the
control law itself (Pitch passes its target through, #50). Confirm
architecture direction with the user before building that out.

Build: `pio run -e <matek_h743|afroflight32|nexus_xr>` (from repo root).
`python scripts/ci_check.py` runs what CI runs: the builds plus size and
stack limits (`.docs/ci.md`).
Tests on the PC: `python scripts/run_tests.py` (gcc; `tests/`, #107).

## Layout

- `README.md` — short overview + status, points into the docs below
- `.docs/hardware.md` — target board details
- `.docs/cli.md` — the USB-serial CLI: wiring, which boards have it, how
  to add a command
- `.docs/bench.md` — the bench server (Raspberry Pi): CLIs over the network,
  `scripts/bench_flash.py`
- `.agents/AGENTS.md` — full cross-tool architecture/context notes (the
  primary reference — this file doesn't repeat it)
- `platformio.ini` — one `[env:...]` per board target; see its own
  comments for the multi-target wiring approach and FPU-flag wrinkles
  found during bring-up (don't duplicate FPU flags between `build_flags`
  and `custom_helm_fpu_flags` — see `scripts/add_freertos.py`'s comment
  for why that already caused a real bug once). Every env builds with
  `-Werror=undef` and `-Werror=implicit-function-declaration` -- a
  misspelled/renamed `HELM_*` flag in `#if` fails the build instead of
  silently compiling a feature out; if a vendor header trips it, define
  that macro to `0` in the env (see matek_h743's) rather than dropping
  the flag
- `boards/<target>/` — per-board `board.c`/`board.h` (clock config,
  `board_init()`), `board_features.h` (capability flags, output labels,
  default ports), `board_servo.h` (servo pins/timers), `board_hal.h`,
  `FreeRTOSConfig.h`. Board facts go here, never `#if defined(STM32...)`
  in shared code (#105)
- `lib/` — chip/protocol-based drivers and hardware-independent logic,
  shared across boards (see `lib/README.md` for the convention before
  adding anything here)
- `vendor/freertos-kernel/` — vendored FreeRTOS-Kernel subset, Cortex-M3
  and Cortex-M7 ports both in use (see its README for why it's not a
  submodule)
- `scripts/add_board.py`, `scripts/add_freertos.py` — PlatformIO
  extra_scripts wiring the per-board source and vendored kernel into each
  env's build; both read `custom_helm_*` options from `platformio.ini`
- `src/main.c` — single composition root for every board: starts the
  modules `board_features.h` enables

## Suite context

This is one repo in the larger Heimdall Suite (personal RC electronics
project, org `github.com/heimdall-suite`). Full suite-level context —
including `heimdall-module` and `heimdall-switch`, which this firmware may
talk to — lives in `../heimdall-kickoff.md` (one level up, outside this
repo).
