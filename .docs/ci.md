# CI

Issue #89. One check, `build`, on every PR and on `main`
(`.github/workflows/build.yml`). The same thing locally, with `pio` on the
path:

    python scripts/ci_check.py

- **Tests** (#107): plain C tests in `tests/`, run on the PC with gcc;
  `ci_check.py` runs them first, or alone `python scripts/run_tests.py`.
  `tests/stubs/` stands in for FreeRTOS and a board, so code that only
  uses those is tested unchanged. In CI they're a step of their own, before
  PlatformIO is installed, and Linux adds the address and
  undefined-behavior sanitizers. A failing test fails `build`, so blocks
  the merge.
- **Radio scripts** (#76): `tests/radio/run_lua.py` runs each radio's
  Lua settings script (X9D, GX15) in a fake EdgeTX against the real
  protocol core, over each link the radio speaks, in Lua 5.2 and 5.3;
  the GX15's also by touch. It needs `pip install lupa`, so
  `ci_check.py` doesn't run it; CI does, in a step of its own.
- **Build:** `matek_h743`, `matek_h743_test`, `afroflight32` and
  `nexus_xr`.
- **RAM and flash:** a ceiling per board. The change against the base is in
  the run's summary.
- **Stack frames:** a limit per function in our own code (not ST's HAL).
  Functions that run only at startup or on a large stack are named
  exceptions with their own ceiling.
- **Stack per task** (#91): the worst call chain plus what a task switch
  saves, against the task's stack, HAL and C library included
  (`scripts/stack_check.py`). At least 16 bytes must be left: FreeRTOS takes
  a write to the last 16 as an overflow. Function pointers are listed by
  hand, and an unlisted one fails.
- **Firmware:** each run keeps the `.bin` and `.elf` files. Never flash
  `matek_h743_test` onto a board that goes in a boat.

Limits and exceptions are in `scripts/ci_check.py`. A CI build is made from
the PR's own commit, so `cfg info` names a real one.

## What a green check doesn't say

- **Not what interrupts need.** They run on the main stack, which isn't
  checked.
- **Not that the stack figures are exact.** They are a worst case, usually
  above what the board measures. A wrong list of function pointers can make
  them too low, so measure the high-water mark on the board all the same.
- **Nothing about timing, pins or signals.** That takes the bench.

## Versions

The platform, compiler, linker scripts and HAL packages have exact versions
in `platformio.ini`, and PlatformIO itself in the workflow. Change them in a
PR of their own, and retest on the bench.
