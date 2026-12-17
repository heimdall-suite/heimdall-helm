# Sensors

Status: mostly implemented. IMU and baro are real, bench-verified
onboard drivers on both `matek_h743` and `afroflight32`
([#26](https://github.com/heimdall-suite/heimdall-helm/issues/26)/[#27](https://github.com/heimdall-suite/heimdall-helm/issues/27)/[#23](https://github.com/heimdall-suite/heimdall-helm/issues/23)).
Battery voltage/current and GPS are real on `matek_h743` only, pending
bench-verification for the 2026-09-24 race
([#24](https://github.com/heimdall-suite/heimdall-helm/issues/24)/[#40](https://github.com/heimdall-suite/heimdall-helm/issues/40));
`afroflight32` has no equivalent hardware yet
([#46](https://github.com/heimdall-suite/heimdall-helm/issues/46)). A
magnetometer ([#48](https://github.com/heimdall-suite/heimdall-helm/issues/48))
is backlog on `matek_h743` only — a peripheral like GPS, not something
either board has onboard, and no real module is in hand yet to build a
driver against; not planned for `afroflight32` at all, unlike GPS/battery's
[#46](https://github.com/heimdall-suite/heimdall-helm/issues/46) parity
tracking, given that board's tight RAM budget. See
[.docs/hardware.md](../hardware.md)'s feature matrix for the full
per-board breakdown, and [README.md](README.md) for how this page fits
with the rest of the architecture docs.

## IMU axes and calibration

Decided in #75. `imu_get_latest()` gives the boat's own axes (forward,
right, down), with bias and mounting removed. Gyro positive: roll right,
bow up, turn right. Accel is specific force: level and still is
(0, 0, -1) g.

- **Chip on the PCB**: a fact per board, `HELM_IMU_CHIP_TO_BOARD` in
  `board_features.h`.
- **Board in the boat**: `imu.mount`, the board's arrow clockwise from the
  bow in 90° steps. Upside down and on edge aren't supported.
- **`imu accel 1`, turn 180°, `imu accel 2`**, on the bench, once per board
  (#173): the accelerometer's offset (`imu.acc.x`/`.y`, mg, chip axes),
  taken off every sample before anything else. Turned on the same spot, a
  real tilt of the surface changes sign and an offset doesn't, so half the
  sum of the two readings is the offset (`lib/sensors/accel_offset.c`). It
  matters in turns: the gyro turns around true vertical, the estimator
  takes the accelerometer's "down", and the Naze32's ~50 mg (3°) made a
  heeled turn drift 2-5°. A rotation can't remove an offset, so this comes
  before `imu calibrate`, and resets `imu.calibrated`.
- **`imu calibrate`**, boat still and level: saves the gyro bias
  (`imu.gyro.*`, chip axes), the board's tilt (`imu.level.*`) and
  `imu.calibrated`. The tilt is a rotation applied to accel and gyro alike,
  so a board that sits crooked doesn't turn yaw into pitch.
- **Every boot**: the bias is measured again if the boat lies still for 1 s,
  in RAM only. Until then the saved one is used, so a reset while driving
  waits for nothing. A slow, steady turn also looks still, so a bias more
  than 5 °/s from the saved one is ignored.
- `ImuSample.calibrated` is false until `imu calibrate` has been run.

## Compass heading

Decided in #177. `MagSample` stays in the chip's axes, raw, as the field
`mag.x/y/z` shows. The heading is computed on top of that, each sample,
**from the compass module alone**: it never needs the flight
controller's IMU or attitude.

- **Calibration** (`mag calibrate`, `lib/sensors/mag_cal.c`, PC-tested):
  hard iron (an offset, `mag.off.*`) and full soft iron (a symmetric
  3×3 matrix: `mag.scale.*` its diagonal, `mag.soft.xy/xz/yz` the rest),
  from a least-squares fit of a general ellipsoid to samples taken while
  the module is turned every way; corrected = soft × (raw − offset).
  Sums are kept, not samples (about 600 bytes). After 250 samples the
  fit is redone every 50; once half the sphere is covered, a sample more
  than 25 % off the fitted radius is left out, so a bump near a steel
  desk doesn't move the centre. Min/max, tried first, was 12 µT off on
  one axis on the bench.
- **Checks before it's accepted**: coverage, the corrected sphere in 24
  sectors (a cube's faces, each in four), at least 75 % with 3 samples
  each; the residual, how round the corrected samples are, at most 5 %
  (noise is well under 1 %; more is a field that bends as the module
  moves); the radius an Earth field (15–100 µT); and the soft-iron
  matrix within what the params hold.
- **Flat turn after it** (`mag level`, #180): the module turned once
  around, level, at one spot. A level-only heading depends mostly on the
  horizontal circle's centre, and a tumbling calibration near steel can
  miss it by a few µT (on a nailed floor: ±25°). A circle fitted to the
  corrected horizontal field gives the centre; the offset moves by it. If
  the vertical part moves more than 1.5 µT around the turn, the module
  wasn't level or that spot isn't clean, and it's refused.
- **Chip in the module**: a fact per module (`kChipToModule` in
  `mag.c`): the Holybro M9N's IST8310 has forward +Y, right +X, down +Z.
  Checked on the bench, N/E/S/W.
- **Module in the boat**: `mag.mount`, the arrow clockwise from the bow in
  90° steps, as `imu.mount`.
- **Level only**: the heading is the corrected field's forward and right
  parts, as on any magnetic compass. Right while the module is level;
  heel and pitch swing it. Here the field dips about 70°, so 10° of heel
  heading north or south is about 26°, little heading east or west.
  Optional tilt correction may come later on top, never as a
  requirement. Magnetic, not true: no declination.
- **Calibrate where it's mounted, away from other steel.** The horizontal
  field is only about 17 µT of about 50, so an offset error of a few µT
  moves the heading by tens of degrees. A desk that bends the field gets
  fitted as the module's own iron; the boat's own iron belongs in it,
  so the real calibration is done mounted, outdoors (from the radio,
  #180).

## Consumers

Three independent consumers read sensor data, each at its own rate: a
[control loop](control-loops.md), [blackbox/logging](logging.md), and
[telemetry feedback](telemetry.md). This works because every driver
exposes a **latest value + status**, not a stream — see `lib/README.md`'s
driver convention. A slower consumer (logging, telemetry) just samples
"current state" less often than the control loop does; none of them need
every individual raw sample, matching `aoa-boat-controller`'s own
blackbox precedent (a fixed sampling rate, not raw capture).

**Onboard vs. peripheral** — two different presence models, not just a
labeling difference. An earlier version of this section described
`HELM_HAS_GPS` as the correct shape for a peripheral sensor; it wasn't —
see [ports.md](ports.md) for the full corrected model and why. Summary:
- **Onboard** (e.g. the board's own IMU/baro): presence is a *compile-time*
  fact, true only where there's *never* a real reason to choose
  differently — `board.c` always wires it up for that board type. This is
  what `board_features.h`'s `HELM_HAS_*` flags model, unchanged.
- **Peripheral** (e.g. GPS, an external compass): presence and wiring are
  *runtime* facts — the same board could have one attached to any of
  several candidate ports, or not at all. Each peripheral-hosted sensor is
  its own subsystem owning `<subsystem>.port`/`.protocol`/`.source`
  params ([ports.md](ports.md)) rather than a single board-level compile
  flag. `lib/sensors/gps.c` (`matek_h743`, issue #40) is the first real
  driver here, being refactored onto the corrected model by issue #56;
  `lib/sensors/mag.c` (issue #57, supersedes the placeholder scope of the
  old #48) is the second, and specifically demonstrates that "onboard vs.
  peripheral" isn't fixed per sensor *type* — a magnetometer can
  legitimately be onboard on one board and peripheral on another, unlike
  IMU/baro which are never anything but onboard. Hot-plug absence
  (nothing physically connected) and "no port assigned" collapse into the
  same case either way: `gps_get_latest()` reports `SENSOR_STATUS_FAILED`
  for as long as nothing answers, never a fabricated last-known value.

**Hard-required vs. optional/soft-dependency** — a third status tier
beyond a driver's own `OK`/`STALE`/`FAILED`. Example: the IMU is
hard-required for Pitch/Roll control (see
[control-loops.md](control-loops.md)'s Status line for the attitude
estimation/Pitch/Roll issues, #49/#50/#51) — missing it means that
control loop can't run meaningfully, and should degrade toward
passthrough. An external
compass (issue #48) is optional — it *grounds* the yaw axis (corrects for
gyro drift over time), but a yaw-holding loop still functions without
one, just with more drift, no fallback needed. This distinction lives in
the *consumer*
(the control loop decides how much it needs a given input), not in the
driver — drivers stay dumb and report a generic status regardless of who's
reading them or how critical they are to that reader.

See [control-loops.md](control-loops.md)'s Timing/rates section for how
sensor read/fusion rate relates to (and is decoupled from) control loop
execution rate.
