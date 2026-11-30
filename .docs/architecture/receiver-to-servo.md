# Receiver-to-servo flow

Status: implemented on `matek_h743`, with mapping/output/servo (shared
code) also running on `afroflight32`. See [README.md](README.md) for how
this page fits with the rest of the architecture docs.

| Stage | `matek_h743` | `afroflight32` | `nexus_xr` |
|---|---|---|---|
| Control: mode/target loop (placeholder, no real PID yet) | [![done #35](https://img.shields.io/badge/done-%2335-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/35)&nbsp;[![done #38](https://img.shields.io/badge/done-%2338-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/38) | [![done #35](https://img.shields.io/badge/done-%2335-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/35)&nbsp;[![done #38](https://img.shields.io/badge/done-%2338-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/38) | ![not ported](https://img.shields.io/badge/not_ported-lightgrey) |
| Mapping: function/input | [![done #34](https://img.shields.io/badge/done-%2334-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/34) | [![done #34](https://img.shields.io/badge/done-%2334-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/34) | ![not ported](https://img.shields.io/badge/not_ported-lightgrey) |
| Output: mapping (failsafe/reverse/endpoint) | [![done #36](https://img.shields.io/badge/done-%2336-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/36)&nbsp;[![done #37](https://img.shields.io/badge/done-%2337-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/37) | [![done #36](https://img.shields.io/badge/done-%2336-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/36)&nbsp;[![done #37](https://img.shields.io/badge/done-%2337-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/37) | ![not ported](https://img.shields.io/badge/not_ported-lightgrey) |
| Output: params-backed trim | [![done #39](https://img.shields.io/badge/done-%2339-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/39) | [![done #39](https://img.shields.io/badge/done-%2339-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/39) | ![not ported](https://img.shields.io/badge/not_ported-lightgrey) |
| RX: CRSF decode | [![planned #9](https://img.shields.io/badge/planned-%239-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/9) <br />(stub) | [![planned #9](https://img.shields.io/badge/planned-%239-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/9) <br />(stub) | ![not ported](https://img.shields.io/badge/not_ported-lightgrey) |
| RX: SBUS decode | [![done #8](https://img.shields.io/badge/done-%238-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/8) | [![planned #29](https://img.shields.io/badge/planned-%2329-blue)](https://github.com/heimdall-suite/heimdall-helm/issues/29) <br />(stub today, always failsafe) | ![not ported](https://img.shields.io/badge/not_ported-lightgrey) |
| Servo: real PWM driver | [![done #31](https://img.shields.io/badge/done-%2331-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/31) | [![done #31](https://img.shields.io/badge/done-%2331-brightgreen)](https://github.com/heimdall-suite/heimdall-helm/issues/31) | ![not ported](https://img.shields.io/badge/not_ported-lightgrey) |

"Real, not just hardcoded" is a spectrum here, not a single line:
mapping/control/output/servo all run the same shared code on both
boards, and routing is per-vehicle configuration since #72: which channel
feeds each function input (`pitch.mode.ch`, `pitch.target.ch`) and what
drives each output (`out<N>.src`: off, CH1–CH16, or a function) are
params. What's still placeholder is the control math itself (Pitch passes
its target through) — see repo root README's Status section.

```mermaid
%%{init: {'theme': 'redux', 'look': 'neo'}}%%
flowchart LR
    subgraph Input["Input (exactly one compiled per board)"]
        direction TB
        subgraph SBUS
            direction TB
            DSBUS["Decode<br/>(+ explicit frame-lost/<br/>failsafe bits)"]
            TOSBUS["Timeout watchdog<br/>(backstop)"]
            DSBUS --> OUTSBUS["channels + status"]
            TOSBUS --> OUTSBUS
        end
        subgraph CRSF
            direction TB
            DCRSF["Decode"]
            TOCRSF["Timeout watchdog<br/>(only mechanism —<br/>no in-frame bits)"]
            DCRSF --> OUTCRSF["channels + status"]
            TOCRSF --> OUTCRSF
        end
    end

    MAP["Function/input mapping<br/>(mode/target failsafe<br/>substitution happens here)"]
    CTRL["Control loops<br/>Pitch and/or Roll"]
    OUT["Output mapping<br/>(passthrough failsafe<br/>substitution happens here)"]
    SERVO["Servo driver"]
    SENS["Sensors<br/>onboard: IMU, baro<br/>peripheral: compass, ..."]
    LOG["Blackbox / logging"]
    TEL["Telemetry feedback"]

    OUTSBUS --> MAP
    OUTCRSF --> MAP
    MAP -->|"mode / target functions"| CTRL
    MAP -->|"passthrough channels"| OUT
    CTRL --> OUT
    OUT --> SERVO

    SENS -.->|"latest value + status,<br/>each consumer reads at its own rate"| CTRL
    SENS -.-> LOG
    SENS -.-> TEL
```

Passthrough channels skip the control loops entirely — they go straight
from input mapping to output mapping. Only channels mapped to a mode or
target function feed a control loop (see [control-loops.md](control-loops.md)
for what happens there).

## Function/input mapping

Assigns semantic meaning to each raw RX channel — configurable, not
hardcoded. A channel is either a straight **passthrough** (raw value flows
through unmodified) or a named **function** (a mode switch, or a target/
setpoint value feeding a control loop).

Example table:

| Channel | Mapping |
|---|---|
| CH1 | Passthrough |
| CH2 | Pitch mode `[Off / Limit / Active]` |
| CH3 | Passthrough |
| CH4 | Pitch target |
| CH5 | Passthrough |
| CH6 | Roll mode `[Off / Active]` |
| CH8 | Passthrough |
| ... | ... |

This is the layer that makes RX pluggable (SBUS vs. CRSF) invisible to
everything downstream — control loops and output mapping only ever see
named functions/passthroughs, never raw channel numbers or a specific
protocol's framing.

## Failsafe

Split across two stages by what each one actually knows, not handled in
one place the way an earlier version of this doc described:

- **Not in the RX driver** (`sbus.c`/`crsf.c`) — a protocol driver
  shouldn't know that CH2 means "Pitch mode." It only reports channels +
  an honest signal status.
- **Mode/target functions: substituted at the input mapping stage**,
  because that's the only place that knows both the RX signal status
  *and* what a mapped channel semantically means. A mode function forces
  to a safe mode (most likely `Off`); a target function forces to a safe
  setpoint. A mode forced to `Off` during failsafe produces no output
  using the exact same "Off produces no output" behavior that already
  exists for a pilot deliberately selecting `Off` — control loops don't
  need any failsafe-awareness of their own for this path.
- **Passthrough channels: substituted at the output mapping stage
  instead**, per physical servo slot, each independently configured to
  either hold its last known value or snap to a fixed configured preset.
  Deliberate departure from "the mapping stage is the only place that
  knows enough": a passthrough channel carries no semantic meaning for
  input mapping to substitute *against* in the first place, and input
  mapping doesn't even know which physical slot(s) a passthrough channel
  will eventually land on (`lib/output/`'s own table decides that) — so
  "what's safe here" is a property of the physical actuator output
  mapping already owns the assignment for, not of the raw input channel.
  This does mean output mapping (and, for a control-loop-fed slot, that
  loop's own output) needs failsafe-awareness after all, unlike the
  "nothing downstream needs it" framing this section used to have for
  every path uniformly.

The **servo driver** stays failsafe-unaware either way — it doesn't know
or care whether a value came from passthrough or a control loop, and by
the time output mapping hands it a value, that value is already the
final, failsafe-substituted-if-needed one.

**Control-relevant status is only two tiers, `OK` vs. `FAILSAFE`** — a
brief frame-loss gap doesn't need its own behavioral branch, because
"hold the last known value" isn't something that needs code to make
happen: the driver simply doesn't update its latest-value struct on a
failed decode, so any consumer reading it already sees the previous good
values, automatically. There's no point where the mapping stage needs to
notice a gap and *decide* to hold — holding is just what "no update
happened" already looks like.

A finer-grained frame-loss signal (SBUS's explicit bit, or a receive-age
timer for CRSF) is real and useful, but as **diagnostic data for
logging** — not as a third status tier other logic branches on, and not
as telemetry content either: real link-quality/RSSI is the receiver's
own responsibility to report, independent of the FC, on both protocols
(see [telemetry.md](telemetry.md)'s "Link quality is not gathered here").
Keep it as a separate field (e.g. a last-frame-age or loss counter)
alongside the `OK`/`FAILSAFE` status, consumed by logging the same
"latest value" way sensor data is, rather than folding it into the value
that gates mapping-stage substitution.

**No separate pipeline stage needed to normalize any of this** —
`lib/rx/rx.h`'s interface contract already guarantees `sbus.c` and
`crsf.c` report the same shape, regardless of how each arrives at it. The
mapping stage (and everything after it) never needs to know which
protocol is in use.

That said, the two drivers aren't fully independent in *how* they detect
loss, which is worth designing for even though it doesn't change the
external interface: **SBUS needs a receive-timeout backstop too, not just
its explicit bits.** The failsafe bit only tells you the *receiver*
detected its own RX-to-TX link is down — it says nothing about the wire
between the receiver and this board being cut, or the receiver itself
crashing/browning out, both of which mean no more frames arrive at all,
bit or no bit. So a generic "haven't seen a valid frame in N ms" watchdog
belongs once in `lib/rx/` as shared internal code, used by `crsf.c` as its
*only* detection mechanism and by `sbus.c` as a backstop layered under its
faster, bit-based detection. The bit-parsing itself stays entirely inside
`sbus.c` — CRSF has no equivalent, so there's nothing to share there.

Resuming: once RX status returns to `OK`, the mapping stage presumably
goes back to passing real values through immediately — no separate
"recovery" state currently planned, but worth confirming once this gets
built.

**Not yet decided**: the actual failsafe *values* — what mode is safe per
axis, what a passthrough channel's per-slot preset value should be. Hold-
last vs. fixed preset is no longer an either/or architecture question
(above: both exist, configured per physical slot), but which one a given
slot should actually use, and what the preset value is, is still a real
per-function, per-boat decision — flagged here as open rather than
guessed at.

## Output mapping

Maps named signals — passthrough channels or a control loop's output — to
physical servo slots. Configurable the same way the input mapping is.
Also where passthrough failsafe substitution happens (see "Failsafe"
above) — each physical slot fed by a passthrough channel carries its own
hold-last-vs-fixed-preset config, independent of every other slot.

Example table:

| Servo | Source |
|---|---|
| S1 | CH1 |
| S2 | Pitch control output |
| S3 | CH3 |
| S4 | Roll control output |

This is also where every other **physical-actuator fact** lives — not
just failsafe substitution above, but direction and endpoint trim
too. All three share the same reasoning: they're properties of the
physical servo itself (its mechanical travel limits, install orientation,
horn/linkage-geometry trim), not of whatever signal happens to be
driving it, and this is the one stage that actually knows which physical
slot a signal lands on.

- **Direction/reverse**: some physical servos are mounted such that a
  normal command drives them backwards from what's intended. Each slot
  carries its own independent reverse flag (function-fed slots only —
  see passthrough below). Reverse mirrors around the
  slot's own **center**, not the midpoint of min/max: source min lands on
  output max and vice versa, while center (subtrim) stays put, so a
  reversed slot with an asymmetric center still rests at that center
  with the stick centered.
- **Endpoint/subtrim (min/center/max)**: each slot has its own physical
  travel range. A source's value is scaled into that range piecewise —
  source-min→slot-min, source-center→slot-center, source-max→slot-max,
  as two independent linear segments. All three are absolute µs, and
  center *is* the subtrim (there's no separate offset).
  **The asymmetry this gives is intended, not a bug.** With e.g.
  900/1520/1600 the stick's lower half covers 620 µs and its upper half
  80 µs. An aircraft surface wants a neutral point with equal authority
  either way; a boat's trim tab has no meaningful neutral, only the
  travel its linkage allows on each side, and this lets the full stick
  use exactly that.
- **Passthrough is pure passthrough** (owner's rule): whatever comes in
  goes out. A passthrough slot ignores min/center/max and reverse
  entirely; raw ticks become µs with the standard SBUS/CRSF conversion
  (µs = 1500 + (raw − 992) × 5/8, so 172/992/1811 → 988/1500/2012 and the
  full 0–2047 → 880–2159, letting extended transmitter endpoints through).
  Channels that want symmetric authority (throttle, rudder, pipe
  adjustment) are passthrough and get their endpoints, subtrim, reverse
  and expo in the transmitter. Only the slot's failsafe policy and an
  absolute 500–2500 µs electrical guard apply. min/center/max/reverse
  (the `out<N>.*` params) only affect function-fed slots, such as Pitch.
- **Each slot's source is a setting** (`out<N>.src`, #72, reboot-only):
  `0` = off (no pulses: a 0 µs pulse keeps the line low, so a servo goes
  limp and an ESC sees signal loss), `1`–`16` = passthrough CH1–CH16,
  `32`+ = a function (`32` = Pitch; new functions append). Several slots
  may share a source. Defaults reproduce the old compiled-in table (slot 1
  = Pitch, the rest their same-numbered channel).
- A **function's output is not guaranteed to share passthrough's known
  raw-channel range** — in the general case a function could be purely
  sensor-driven, using zero or more RX inputs only to alter its behavior
  (mode/target), not to define its output's scale. A passthrough
  channel's source range is always the RX driver's own raw range; a
  function-fed slot may instead declare its own real source range, so
  its value gets scaled correctly rather than silently misread as if it
  were in the RX channel's raw range.
- A slot's **fixed failsafe value is a literal physical position** in
  that slot's own output range, not a source-range value run through the
  normal scale/reverse pipeline — the whole point of a fixed failsafe
  value is "snap to this known-safe physical spot," independent of
  source range or wiring direction.

## Servo driver

Takes the final per-servo values from the output mapping stage and drives
the actual PWM/output hardware (issue #31: standard STM32 timer output-
compare PWM, one shared implementation for both boards). Doesn't know or
care whether a given servo's value came from passthrough or a control
loop.

PWM frame rate (50Hz, the standard hobby-servo rate, or 250Hz/333Hz for
digital servos that support one of those) is one persisted setting for
every slot, not per-slot or per-timer — period is a per-timer property,
shared across every channel on it, so slots sharing a timer group can
never run at different rates. Whether every servo on a given timer group
actually supports the selected rate is a fact about that specific
installation's hardware, not something this driver can verify on its
own — put servos with different rate ceilings on different timer
groups if they need different rates (this project's own bench mix:
AGFRC B24CLM/B44DLM at 333Hz, a BMS-760MG at 250Hz).

Bench-verified with a real external USB logic analyzer (sigrok/
fx2lafw, issue #31), not just CLI-reported values: both period and pulse
width measured directly on matek_h743's S3 output at all three rates --
50Hz (20.0ms / 7.75% duty), 250Hz (4.0ms / 38.75% duty), and 333Hz
(3.0ms / 51.67% duty) -- matching the commanded value exactly in every
case. This same pass caught a real bug: output.c's slot names were
originally a generic S1-S8, not this board's actual physical silkscreen
labels (S3-S10 -- see servo.c's own padConfigs[] comment) -- a probe on
the board's real "S1" pad (which drives nothing) read as no signal at
all until the naming was corrected to match, exactly the "wrong pairing
hidden behind a table nothing double-checks against the datasheet"
failure mode issue #31's own text already warned about.
