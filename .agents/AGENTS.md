# Agent instructions

Cross-tool instructions for any AI coding agent working in this repo (Claude
Code has its own additional notes in `/CLAUDE.md` at the repo root).

## Status

Toolchain decided, and bring-up + multi-target structure milestone
reached: PlatformIO, `framework = stm32cube` (raw HAL/LL, no Arduino — the
user explicitly doesn't want Arduino, having weighed it against the pain
`aoa-boat-controller`'s `platformio.ini` documents fighting the Arduino
core's assumptions) + FreeRTOS (vendored, see `vendor/freertos-kernel/`'s
README).

Three targets are structurally supported from the start (`platformio.ini`
has one `[env:...]` per board): `matek_h743` (STM32H743) and `afroflight32`
(STM32F103) both build and link cleanly, each with its own real,
bench-derived clock config ported from `aoa-boat-controller`. `nexus_xr`
(STM32F722, the RadioMaster Nexus-XR) is the third:
`boards/nexus_xr/` builds from Rotorflight's RDMS-NEXUS_XR.config (the
board's reference design) and INAV's NEXUSX target, and runs on the bench
since 2026-12-03 (`.docs/hardware.md`'s bring-up checklist says what was
checked): `boards/nexus_xr/board.h` says which facts come from where and
where the two disagree. The HSE crystal is in neither
config; `board.c` measures it at boot and runs on HSI unless it is 8 MHz
(`diag clock`). Don't add pin or clock facts that neither source states.

The per-board split follows `lib/README.md`'s chip-not-board axis: drivers
go in `lib/<subsystem>/<chip>.c`, reused across any board with that chip,
NOT duplicated per board the way `aoa-boat-controller` did (its own
`platformio.ini` documents the LDF trap that split caused — nested
per-target library folders silently drop out of the build unless
explicitly listed in `lib_extra_dirs`). `boards/<target>/board.c` only
decides which driver instances a board wires up.

`pio run -e <target>` builds each env individually from repo root (no
lint/test commands yet; CI and its size/stack limits: `.docs/ci.md`). `matek_h743` is now flashed/bench-verified on
real hardware: `pio run -e matek_h743 -t upload` goes out over its ROM
USB DFU bootloader (dfu-util) — no ST-Link/CubeProgrammer involved, and
none is used for any target in this project. Once firmware with
`HELM_FEATURE_CLI`/`HELM_HAS_ROM_BOOTLOADER_JUMP` is already running, its
own `dfu` CLI command (`lib/bootloader/stm32h7.c`) jumps it into that
bootloader in software, over the same USB cable, no button press needed.
`afroflight32` does NOT flash via USB DFU, unlike matek_h743 -- that was
this doc's own earlier guess, corrected once aoa-boat-controller's real
firmware for this exact physical board was actually checked (#12/#13):
its "USB" port is an onboard USB-serial converter chip wired to USART1,
not this chip's native USB peripheral at all, so flashing goes over that
same UART against the STM32's built-in serial ROM bootloader instead, and
its CLI (`HELM_FEATURE_CLI`, now on) runs over that same UART bridge too
-- see `.docs/cli.md` and `lib/usb_cdc/stm32f1.c`'s own header comment
for the full story. It DOES now get the `dfu` bootloader-jump command too
(issue #28, `lib/bootloader/stm32f1.c`) -- bench-confirmed reliable across
repeated cycles: no more manual BOOT0-strap needed for either board.
Different mechanism from matek_h743's (this chip's plain UART ROM
bootloader, AN3155 protocol, reached over the same USART1/USB-serial
bridge already used for the CLI, not USB DFU class -- backed by this
chip's real BKP peripheral backup registers rather than H7's RTC ones,
see that file's own header comment), same `HELM_HAS_ROM_BOOTLOADER_JUMP`
capability shape. Both the flash-over-UART path and the CLI running over
that same UART bridge are bench-verified on the real unit (#13, which
also fixed a VTOR + heap-exhaustion bug found in the process).
`nexus_xr` flashes over USB DFU, like `matek_h743` (see above).

The module architecture is decided and implemented: one FreeRTOS task
per module, latest-value queues, a supervisor that substitutes fallback
values and feeds the watchdog, and named task priorities
([module-architecture.md](../.docs/architecture/module-architecture.md),
#77, #78). `src/main.c` is the composition root that starts them.

## Context

Part of the Heimdall Suite (personal RC electronics project, org
`github.com/heimdall-suite`). Suite-level context — including
`heimdall-module` and `heimdall-switch` — lives in `../heimdall-kickoff.md`,
one level up in the local workspace (not tracked in this repo). Read that
before assuming intent not captured here.

## What this firmware does

`heimdall-helm` brings the flight-controller approach — pluggable sensor
drivers, a parameter system, data logging, and an active control loop
driving actuators — to boats. This doesn't really exist on the generic RC
TX/RX market today: sensor/telemetry ecosystems are locked per radio vendor
(FrSky S.Port, Futaba SBUS2/FBUS, HoTT, Jeti EX), unlike the vendor-agnostic
sensor bus approach flight controllers (ArduPilot/PX4/Betaflight) take.

Originally named `heimdall-nexus`; renamed to avoid colliding with the
RadioMaster Nexus-XR (a real product, unrelated to this project — a
flybarless-helicopter flight-controller board: STM32F722 + ICM42688P +
onboard dual-SX1281 ExpressLRS receiver, not a transmitter). Nexus-XR is
the preferred target hardware for this firmware to eventually run on, but
don't hard-lock design decisions to it — multiple board targets stay in
scope.

Four core features to keep central to any architecture decision:

1. **Sensor abstraction** — any sensor (I2C/UART/etc.), not tied to one
   radio vendor's proprietary telemetry protocol
2. **Data logging** — blackbox-style, for post-sail tuning and debugging
3. **Parameter system** — runtime-adjustable, persisted
4. **Control loop** — actively drives control surfaces (rudder, throttle,
   trim, thrusters, etc.)

Built from scratch, not a straight port of `aoa-boat-controller` — but
specific known-good facts from it (bench-confirmed clock configs, chip
identities) are worth pulling in deliberately, same way `boards/matek_h743/
board.c` and `boards/afroflight32/board.c` already did for their clock
trees. See [hardware.md](../.docs/hardware.md) for target board details.

`afroflight32` is deliberately resource-constrained (20KB RAM / 128KB
flash — the H743's FreeRTOS heap alone is configured larger than this
board's entire RAM) and carries a genuinely reduced feature set, not just
"not implemented yet." Each board's `board_features.h` declares
`HELM_HAS_*` (hardware facts: is a chip physically wired) and
`HELM_FEATURE_*` (deliberate software capability toggles) — check
`boards/afroflight32/board_features.h`'s `HELM_FEATURE_*` values before
assuming a feature belongs on every target equally; some of those values
are first-pass placeholders marked TODO, not final decisions, so confirm
with the user before treating them as settled.

## Before scaffolding

Toolchain, multi-target structure and the module architecture are done —
don't re-litigate them, and don't add a board without following the
`boards/<target>/` pattern: board facts live there, never as
`#if defined(STM32...)` in shared code (#105). Still open, and to confirm with the user before building:
the control law (#50), true pitch while accelerating (#126) and logging
(#43). Attitude estimation (#49) exists: `lib/control/attitude.c` and
`attitude_task.c`.
