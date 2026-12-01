# CI

Issue #89. One check, `build`, on every PR and on `main`
(`.github/workflows/build.yml`). The same thing locally, with `pio` on the
path:

    python scripts/ci_check.py

- **Build:** `matek_h743`, `matek_h743_test` and `afroflight32`. Not
  `nexus_xr`, which fails on purpose.
- **RAM and flash:** a ceiling per board. The change against the base is in
  the run's summary.
- **Stack frames:** a limit per function in our own code (not ST's HAL).
  Functions that run only at startup or on a large stack are named
  exceptions with their own ceiling.
- **Firmware:** each run keeps the `.bin` and `.elf` files. Never flash
  `matek_h743_test` onto a board that goes in a boat.

Limits and exceptions are in `scripts/ci_check.py`. A CI build is made from
the PR's own commit, so `cfg info` names a real one.

## What a green check doesn't say

- **Not that a task's stack is enough.** A frame is one function; the check
  doesn't add up what it calls. It would not have caught the overflow in
  #75, where `imu_task` itself used 144 bytes. Measure the high-water mark
  on the board.
- **Nothing about timing, pins or signals.** That takes the bench.

## Versions

The platform, compiler, linker scripts and HAL packages have exact versions
in `platformio.ini`, and PlatformIO itself in the workflow. Change them in a
PR of their own, and retest on the bench.
