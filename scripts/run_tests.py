"""Builds and runs the PC tests in tests/ (#107). Needs gcc.

    python scripts/run_tests.py

A test is tests/test_<name>.c plus an entry in TESTS: the sources it
links with and its include folders. tests/stubs comes first on the
include path: it stands in for FreeRTOS and a board, so code that only
touches those can be tested unchanged. A test may also #include the .c
file it tests, to reach its static functions.
"""
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent

# Most tests link the settings store over a RAM flash, and the fake RTOS.
_WITH_PARAMS = ["lib/params/params.c", "tests/stubs/fake_flash.c", "tests/stubs/fake_rtos.c"]
_RTOS_HEADERS = ["lib/supervisor", "lib/pipeline", "lib/params"]

TESTS = {
    "test_attitude": {"sources": ["lib/control/attitude.c"], "include": ["lib/control"]},
    "test_params": {"sources": [], "include": ["lib/params"]},
    "test_output": {"sources": _WITH_PARAMS,
                    "include": ["lib/output", "lib/rx", "lib/mapping", "lib/control", *_RTOS_HEADERS]},
    "test_sbus": {"sources": ["lib/rx/shared/rx_timeout.c", *_WITH_PARAMS],
                  "include": ["lib/rx", *_RTOS_HEADERS]},
    "test_sport": {"sources": [*_WITH_PARAMS, "tests/stubs/fake_radio_cfg.c"],
                   "include": ["lib/telemetry", "lib/radio_cfg", *_RTOS_HEADERS]},
    "test_gps": {"sources": [*_WITH_PARAMS, "lib/sensors/ubx.c"], "include": ["lib/sensors", *_RTOS_HEADERS]},
    "test_ubx": {"sources": ["lib/sensors/ubx.c"], "include": ["lib/sensors"]},
    "test_ist8310": {"sources": [], "include": ["lib/sensors"]},
    "test_accel_offset": {"sources": ["lib/sensors/accel_offset.c"], "include": ["lib/sensors"]},
    "test_mag": {"sources": ["lib/sensors/mag_cal.c", "lib/sensors/ist8310.c", "tests/stubs/fake_flash.c",
                             "tests/stubs/fake_rtos.c"],
                 "include": ["lib/sensors", *_RTOS_HEADERS]},
    "test_mag_cal": {"sources": ["lib/sensors/mag_cal.c"], "include": ["lib/sensors"]},
    "test_cfg_stream": {"sources": ["lib/cli/cfg_stream.c"], "include": ["lib/cli"]},
    "test_flashlog": {"sources": [], "include": ["lib/blackbox"]},
    "test_hbb": {"sources": ["lib/blackbox/hbb.c"], "include": ["lib/blackbox"]},
    "test_crsf": {"sources": ["lib/rx/shared/rx_timeout.c", *_WITH_PARAMS, "tests/stubs/fake_radio_cfg.c"],
                  "include": ["lib/rx", "lib/radio_cfg", *_RTOS_HEADERS]},
    "test_crsf_telemetry": {"sources": ["lib/telemetry/crsf_telemetry.c", "tests/stubs/fake_rtos.c",
                                        "tests/stubs/fake_radio_cfg.c"],
                            "include": ["lib/telemetry", "lib/rx", "lib/radio_cfg", *_RTOS_HEADERS]},
    "test_radio_cfg": {"sources": ["lib/radio_cfg/radio_cfg.c", "lib/params/params.c",
                                   "tests/stubs/fake_radio_actions.c"],
                       "include": ["lib/radio_cfg", "lib/params"]},
    "test_telemetry": {"sources": ["lib/telemetry/telemetry.c", "tests/stubs/fake_rtos.c"],
                       "include": ["lib/telemetry", "lib/sensors", "lib/mapping", "lib/rx", *_RTOS_HEADERS]},
}


def main():
    if not shutil.which("gcc"):
        print("gcc not found")
        return 1
    mismatch = {p.stem for p in ROOT.glob("tests/test_*.c")} ^ set(TESTS)
    if mismatch:
        print("not both in tests/ and in TESTS:", ", ".join(sorted(mismatch)))
        return 1
    # MinGW has no sanitizers; CI's Linux does.
    sanitize = [] if sys.platform == "win32" else ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    flags = ["-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wdouble-promotion", *sanitize]
    failed = []
    with tempfile.TemporaryDirectory() as out:
        for name, test in TESTS.items():
            exe = str(pathlib.Path(out) / (name + ".exe"))
            files = [str(ROOT / "tests" / (name + ".c")), *(str(ROOT / s) for s in test["sources"])]
            includes = ["-I" + str(ROOT / d) for d in ["tests/stubs", *test["include"]]]
            print("==", name)
            if subprocess.run(["gcc", *flags, *includes, *files, "-lm", "-o", exe]).returncode != 0 \
                    or subprocess.run([exe]).returncode != 0:
                failed.append(name)
    print("FAILED: " + ", ".join(failed) if failed else "All tests passed.")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
