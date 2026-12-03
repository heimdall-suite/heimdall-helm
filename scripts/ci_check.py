"""Runs the PC tests, builds every board and checks size and stack frames
(issue #89).

Same command locally and in CI (.github/workflows/build.yml):

    python scripts/ci_check.py [--base <checkout of the base to compare with>]

CI runs the tests as a step of their own, before PlatformIO is installed,
and passes --skip-tests here.

Not a PlatformIO extra_script, unlike its neighbours. Ceilings are raised
on purpose, in the PR that needs it, never to make a red check green.
"""
import argparse
import os
import pathlib
import re
import shutil
import subprocess
import sys

import stack_check

ROOT = pathlib.Path(__file__).resolve().parent.parent

# Highest allowed share of RAM and flash, percent. afroflight32's RAM is
# the tight one. Its ceilings also keep flash clear of the settings page.
CEILINGS = {
    "matek_h743": (50.0, 50.0),
    "matek_h743_test": (50.0, 50.0),
    "afroflight32": (75.0, 90.0),
    # nexus_xr: flash below 70 %, well short of the settings sector at 75 %.
    "nexus_xr": (50.0, 70.0),
}

# Largest stack frame, bytes, for a function in our own code. The smallest
# task stack is 384 bytes (afroflight32), and a frame isn't the whole
# chain: add the functions it calls, and the saved registers.
MAX_FRAME = 176

# Functions above MAX_FRAME that don't run on a small stack, each with its
# own ceiling. (file, function): (bytes, where it runs)
FRAME_EXCEPTIONS = {
    ("board.c", "system_clock_config"): (352, "startup, main stack"),
    ("board.c", "board_battery_adc_init"): (232, "battery task, 4x stack"),
    ("board.c", "board_cpu_temp_read_c"): (264, "CLI task, 4x stack; ADC3 set up on the first call"),
    ("board.c", "board_gps_uart_init"): (200, "GPS task, 4x stack"),
    ("diag.c", "diag_dispatch"): (336, "CLI task, 4x stack"),
    ("imu.c", "load_calibration"): (224, "startup, and CLI task, 4x stack"),
}

SIZE = re.compile(r"^(RAM|Flash):.*\(used (\d+) bytes from (\d+) bytes\)", re.M)


def build(env, project, out, stack):
    e = dict(os.environ, PLATFORMIO_BUILD_DIR=str(out), PYTHONUTF8="1")
    if stack:
        # For the stack checks. Writes .su files next to the objects, and
        # keeps relocations in the .elf; the code is the same.
        e["PLATFORMIO_BUILD_FLAGS"] = "-fstack-usage -Wl,--emit-relocs"
    r = subprocess.run(["pio", "run", "-e", env, "-d", str(project)], env=e, text=True,
                       encoding="utf-8", errors="replace", stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT)
    sizes = {k: (int(u), int(t)) for k, u, t in SIZE.findall(r.stdout)}
    ok = r.returncode == 0 and set(sizes) == {"RAM", "Flash"}
    if not ok:
        print(r.stdout)
    return ok, sizes


def frames(build_dir):
    """(file, function, bytes, kind) for our own code. ST's HAL is skipped:
    it lies in PlatformIO's own Framework* folders."""
    for su in build_dir.rglob("*.su"):
        if su.relative_to(build_dir).parts[0].startswith("Framework"):
            continue
        for line in su.read_text(encoding="utf-8").splitlines():
            where, size, kind = line.split("\t")
            # file.c:line:column:function
            name, _, _, function = where.replace("\\", "/").split("/")[-1].split(":")
            yield name, function, int(size), kind


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", type=pathlib.Path, help="checkout to compare sizes with")
    ap.add_argument("--out", type=pathlib.Path, default=ROOT / ".pio" / "ci")
    ap.add_argument("--skip-tests", action="store_true", help="CI has run scripts/run_tests.py already")
    args = ap.parse_args()

    failures = []
    if not args.skip_tests:
        tests = subprocess.run([sys.executable, str(ROOT / "scripts" / "run_tests.py")], text=True,
                               encoding="utf-8", errors="replace", stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT)
        print("\n".join(l for l in tests.stdout.splitlines() if not l.startswith("  ok  ")))
        if tests.returncode != 0:
            failures.append("PC tests failed (python scripts/run_tests.py)")
    rows = ["| Board | RAM | Flash | Largest frames |", "|---|---|---|---|"]
    chains = ["| Board | Task | Bytes left | Stack | Worst chain |", "|---|---|---|---|---|"]
    # Old objects would leave .su files of code that no longer exists. Only
    # the two folders made here, whatever --out points at.
    for sub in ("head", "base"):
        shutil.rmtree(args.out / sub, ignore_errors=True)

    for env, ceilings in CEILINGS.items():
        ok, sizes = build(env, ROOT, args.out / "head", stack=True)
        if not ok:
            failures.append(f"{env}: build failed")
            rows.append(f"| {env} | build failed | | |")
            continue
        base = {}
        if args.base:
            ok, base = build(env, args.base, args.out / "base", stack=False)
            base = base if ok else {}

        cells = []
        for kind, ceiling in zip(("RAM", "Flash"), ceilings):
            used, total = sizes[kind]
            pct = 100.0 * used / total
            delta = f" ({used - base[kind][0]:+d} B)" if base else ""
            cells.append(f"{used} B, {pct:.1f} % of max {ceiling:g} %{delta}")
            if pct > ceiling:
                failures.append(f"{env}: {kind} {pct:.1f} % is above {ceiling:g} %")

        found = list(frames(args.out / "head" / env))
        # An empty list means that the check is broken, not that all is well.
        if not any(f == "imu_task" for _, f, _, _ in found):
            failures.append(f"{env}: no stack data for imu_task, the check isn't working")
        for name, function, size, kind in found:
            limit = FRAME_EXCEPTIONS.get((name, function), (MAX_FRAME,))[0]
            if size > limit:
                failures.append(f"{env}: {function} ({name}) has a {size}-byte frame, max {limit}")
            if kind == "dynamic":
                failures.append(f"{env}: {function} ({name}) has a frame of unknown size")
        top = sorted(found, key=lambda f: -f[2])[:4]
        cells.append(", ".join(f"`{f}` {s}" for _, f, s, _ in top))
        rows.append(f"| {env} | " + " | ".join(cells) + " |")

        tasks, problems, _ = stack_check.check(env, args.out / "head" / env)
        failures += [f"{env}: {p}" for p in problems]
        chains += [f"| {env} | `{name}` | {left} | {stack} | {' > '.join(chain)} |"
                   for left, name, stack, chain in tasks]

    report = "\n".join(["## Size and stack", "", *rows, "", *chains, ""]
                       + [f"- **FAILED** {f}" for f in failures]
                       + ([] if failures else ["All within limits."])) + "\n"
    print(report)
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as f:
            f.write(report)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
