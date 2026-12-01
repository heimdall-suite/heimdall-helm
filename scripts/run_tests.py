"""Builds and runs the PC tests in tests/ (issue #49). Needs gcc.

    python scripts/run_tests.py

A test is one tests/test_<name>.c plus the sources listed here. Only code
without FreeRTOS and HAL can be tested this way.
"""
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent

TESTS = {
    "test_attitude": ["lib/control/attitude.c"],
}


def main():
    if not shutil.which("gcc"):
        print("gcc not found")
        return 1
    missing = {p.stem for p in ROOT.glob("tests/test_*.c")} ^ set(TESTS)
    if missing:
        print("not both in tests/ and in TESTS:", ", ".join(sorted(missing)))
        return 1
    # MinGW has no sanitizers; CI's Linux does.
    sanitize = [] if sys.platform == "win32" else ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    failed = []
    with tempfile.TemporaryDirectory() as out:
        for name, sources in TESTS.items():
            exe = str(pathlib.Path(out) / (name + ".exe"))
            files = [str(ROOT / "tests" / (name + ".c")), *(str(ROOT / s) for s in sources)]
            includes = sorted({"-I" + str((ROOT / s).parent) for s in sources})
            flags = ["-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wdouble-promotion", *sanitize]
            if subprocess.run(["gcc", *flags, *includes, *files, "-lm", "-o", exe]).returncode != 0 \
                    or subprocess.run([exe]).returncode != 0:
                failed.append(name)
    print("FAILED: " + ", ".join(failed) if failed else "All tests passed.")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
