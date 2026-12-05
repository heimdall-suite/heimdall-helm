# Telemetry

Status: the core table/gather task and the S.Port adapter are real on
`matek_h743` — table+gather
([#16](https://github.com/heimdall-suite/heimdall-helm/issues/16)/[#17](https://github.com/heimdall-suite/heimdall-helm/issues/17)),
S.Port poll-response
([#18](https://github.com/heimdall-suite/heimdall-helm/issues/18)/[#33](https://github.com/heimdall-suite/heimdall-helm/issues/33)),
battery/GPS fields and S.Port's Lua-push write direction pending
bench-verification for the 2026-09-24 race
([#41](https://github.com/heimdall-suite/heimdall-helm/issues/41)/[#42](https://github.com/heimdall-suite/heimdall-helm/issues/42)).
`afroflight32` has the table/gather task (it compiles unconditionally)
but no S.Port UART transport yet
([#30](https://github.com/heimdall-suite/heimdall-helm/issues/30)), so
nothing puts it on a wire there.

CRSF telemetry ([#19](https://github.com/heimdall-suite/heimdall-helm/issues/19))
runs on `nexus_xr`, two-wire to its built-in receiver (UART5 TX PC12,
`HELM_HAS_CRSF_TX`). So far it sends one frame: pitch mode and target as
text in the flight mode frame (0x21), five times a second, which EdgeTX
shows as the sensor **FM** (`OFF 50%`, `LIMIT 7.0`) without Lua.
Bench-verified with a GX15, 2026-12-03. Set the radio's ExpressLRS
**Telem Ratio** to 1:8: at "Std" (500 Hz) FM updated only every 1-2 s.
`matek_h743` has no CRSF TX yet.

See [README.md](README.md) for how this page fits with the rest of the
architecture docs.

Telemetry is one of three independent consumers of [sensor data](sensors.md)
(alongside the [control loop](control-loops.md) and
[logging](logging.md)), reporting it back toward the pilot's radio.

```mermaid
%%{init: {'theme': 'redux', 'look': 'neo'}}%%
flowchart LR
    SENS["Sensors<br/>(onboard + peripheral)"]
    GATHER["Gather task<br/>xQueuePeek each source,<br/>per-field refresh interval"]
    TABLE["Telemetry table<br/>static, {value, status, last_updated}<br/>per semantic field"]

    subgraph SPORT["S.Port -- always single-wire, polled"]
        direction TB
        POLL["Poll frame<br/>addressed to us"] --> LOOKUP["Table lookup<br/>by sensor ID"] --> RESP["Respond,<br/>same wire"]
    end

    subgraph CRSF["CRSF -- single- or two-wire (per board)"]
        direction TB
        SCHEDULE["Internal priority/rate<br/>schedule picks next field"] --> ENCODE["Encode CRSF frame"]
        ENCODE --> FREE["Two-wire:<br/>free-running TX task"]
        ENCODE --> QUEUE["Single-wire: queued via<br/>rx_crsf_queue_telemetry(),<br/>relayed by lib/rx/crsf.c's<br/>post-decode idle window"]
    end

    SENS -.-> GATHER
    GATHER --> TABLE
    TABLE --> LOOKUP
    TABLE --> SCHEDULE
```

## Link quality is not gathered here

Real link-quality/RSSI is the receiver's own responsibility, on both
protocols -- it never flows through the gather task or the table:

- **CRSF**: the receiver injects its own Link Statistics frames into the
  outbound telemetry schedule autonomously. The FC doesn't decode and
  re-transmit this; the receiver reports itself.
- **S.Port**: RSSI is one of the receiver's own sensor IDs on the bus,
  answered by the receiver itself when polled -- again, not FC-produced.

`RxFrame`'s `frame_loss_count`/`last_frame_age_ms`
([receiver-to-servo.md](receiver-to-servo.md)) are a genuinely different,
FC-local metric -- our own timeout watchdog noticing gaps, not an
RF-level measurement. Since the receiver already reports the real number
independently, pushing our synthetic version out as telemetry too would
be redundant under the same "link quality" label. It stays useful for
our own diagnostics (the `diag` CLI command, later blackbox logging) --
just not as a telemetry table field.

## Protocol is the outermost layer

Same "dumb driver" philosophy already used everywhere else in this
repo (RX doesn't know channel semantics, sensor drivers don't know who's
reading them), applied here: the wire protocol is an adapter around a
protocol-agnostic core, not something the core data model knows about.
S.Port and CRSF differ enormously in *how* they decide what to transmit
and when, but both only ever read from the same table.

## Core: a table, gathered by pull

**Static, not heap-allocated.** One entry per semantic field
(`TELEM_BATTERY_VOLTAGE`, `TELEM_ATTITUDE_PITCH`, `TELEM_RX_LINK_QUALITY`,
...), each holding `{value, status, last_updated}` -- the same shape as
`RxFrame`'s `{channels, status, last_frame_age_ms}`, reusing
[sensors.md](sensors.md)'s `OK`/`STALE`/`FAILED` status model rather than
inventing a new one. A value not refreshed for `TELEMETRY_MAX_AGE_MS`
(3 s) reads `FAILED` from `telemetry_get()` (#100), so a stalled gather
task makes values disappear on the radio instead of freezing there; every
adapter gets that without checking ages itself. Fixed-size and allocated at compile time: the crash
hooks already treat `malloc` failure as a fault condition to guard
against ([module-architecture.md](module-architecture.md)'s Crash
safety section), so a telemetry data model with unpredictable allocation
timing would cut against that.

**Populated by pull, not push**, same convention as every other
inter-stage edge in this codebase
([module-architecture.md](module-architecture.md)'s "Inter-stage data"
section): a single gather task `xQueuePeek`s each source's own
latest-value queue (sensor queues, RX's diagnostic fields) and copies
into the table, rather than every sensor/RX module reaching out to write
into telemetry directly.

**Per-field refresh interval, not one fixed tick.** Onboard sensors and
peripherals warrant different rates -- the gather task runs at the
fastest interval any field needs, skipping fields whose interval hasn't
elapsed yet on a given pass. Same decoupling principle
[control-loops.md](control-loops.md) already uses for sensor fusion vs.
output rate, applied to the telemetry table instead.

Protocol-specific adapters only ever read this table -- they never reach
into individual sensor/RX driver queues directly.

## S.Port: polled, always single-wire

Not a per-board variant -- S.Port is inherently a single shared bus,
multiple physical sensors on one line, addressed by ID. Reactive by
design: the receiver polls for a specific sensor ID, the adapter looks
up the matching table entry, and responds on the same wire within
S.Port's round-trip budget. Precomputing into the table (rather than
reading a live driver queue inside the poll-response path) is what keeps
that response bounded.

**Write direction, added by
[#42](https://github.com/heimdall-suite/heimdall-helm/issues/42)
(pending bench-verify):** a Lua script's `sportTelemetryPush()` call on
the radio rides the bus's own reserved push physical ID
(`SPORT_PUSH_PHYSICAL_ID`, `lib/telemetry/sport.c`), decoded by the same
byte-at-a-time receive state machine as the poll marker. This project
defines its own single-frame `SPORT_SET_PARAM_FRAME_ID` for "set one
`params.h` `ParamId` to one u32 value" rather than implementing generic
MSP-over-telemetry request/response reassembly -- deliberately narrow,
only ever writing `output.c`'s own params-backed trim block
(issue #39's `PARAM_OUTPUT_SLOT_BASE..PARAM_COUNT-1` range), never
`input_mode`/`servo_rate` or anything else, regardless of what a
malformed or unexpected frame claims. `matek_h743`-only so far; `param
set` over the CLI is the confirmed fallback if a board doesn't have this
wired (see [.docs/cli.md](../cli.md)).

## CRSF: scheduled push, wiring varies per board

Unlike S.Port, CRSF's wiring topology is a per-board hardware fact, not
a protocol constant -- confirmed two-wire and single-wire CRSF receivers
both exist. Nexus XR's onboard ExpressLRS receiver is *guessed*
two-wire, not confirmed (same no-fabricated-hardware-facts rule
`boards/nexus_xr/board.c` already follows for everything else about that
board); an external CRSF receiver wired to matek_h743/afroflight32 could
be either. This wants its own per-board `HELM_HAS_*` wiring flag, same
category as SBUS's RX-invert bit.

Also unlike S.Port, CRSF isn't polled for a specific field -- the FC
decides what to send via its own internal priority/rate schedule (e.g.
link stats often, battery rarely), gated only by "is the wire free":

- **Two-wire boards**: an independent TX line, so this can be a normal
  free-running task reading the table on its own schedule -- the same
  shape as a generic `{init, send}` driver.
- **Single-wire boards**: no independent TX line. The encoded frame is
  handed to `lib/rx/crsf.c` via a hook (`rx_crsf_queue_telemetry(frame,
  len)`) and relayed during the shared UART's post-decode idle window,
  not sent directly. `crsf.c` stays dumb here -- it relays opaque bytes,
  it doesn't interpret them, same as it never interprets channel
  semantics for RX.

## Not yet decided

- The semantic field enum itself (which values telemetry reports at
  all) -- grows incrementally as sensors/logging get built out. Test,
  baro, battery, and GPS fields exist today (`telemetry.h`); more will
  follow as more sensors land.
- Exact per-field refresh intervals and the gather task's own period --
  still one fixed 100ms period for every field (`telemetry.c`).
- CRSF's internal priority/rate schedule (which fields, how often) --
  moot until CRSF decode itself exists (#9).
- Naming/shape of the per-board CRSF single-vs-two-wire flag.

Resolved since this list was last written: S.Port sensor-ID assignments
per field are decided (`sport.c`'s `sport_fields[]`, real native FrSky
IDs where one exists, DIY IDs otherwise -- see that file's own
comments). The DIY `0x51xx` block deliberately mirrors
`aoa-boat-controller`'s own ID map (#63), so a radio still set up for
that firmware (stored sensors + `aoamon.lua`) reads Helm correctly:

| ID | Value |
|---|---|
| `0x5100` | heartbeat (uptime seconds) |
| `0x5101` | packed `mode << 16 \| (int16)(target * 100)` -- mode 0=OFF/1=LIMIT/2=ACTIVE; target is degrees (LIMIT/ACTIVE, display-only 0-15 deg scale) or percent of slider travel (OFF) |
| `0x5106` | baro pressure, whole Pa |
| `0x5102`-`0x5105`, `0x5107` | unused on purpose -- that radio setup reads its own meaning into them |

Native IDs in use: `0x0400` (T1, baro temp), `0x0410` (T2, GPS satellites,
sent without a fix too), `0x0210` (VFAS), `0x0200`
(current), `0x0800`/`0x0820`/`0x0830` (GPS lat-lon/alt/speed), `0x0850`
(GPS date and time, alternating, date first: EdgeTX's "Date" sensor, which
with the radio's "Adjust RTC" setting also sets the radio's clock). Pick any
new DIY ID against #63 first -- a collision shows up on the radio as a
plausible-looking wrong value, not an error. The `aoa-boat-controller` `aoamon.lua`-style
config-over-telemetry precedent has a first real answer: S.Port's
push/write direction (above, #42) ties directly into the
parameter-persistence system (#32/#39), not a separate mechanism.
