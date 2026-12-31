"""Builds a board's firmware and flashes it over the network, through a
bench server: a Raspberry Pi with the boards on USB (.docs/bench.md).

    python scripts/bench_flash.py matek_h743 --check   # all but the flashing
    python scripts/bench_flash.py matek_h743

The server is --host or the environment variable HELM_BENCH, as
user@address. Needs ssh and scp with a key that asks for nothing.

The work on the server is bench_remote.py's, copied there on each run.
"""
import argparse
import os
import pathlib
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
BOARDS = ("matek_h743", "nexus_xr", "afroflight32")
SSH_OPTIONS = ["-o", "BatchMode=yes", "-o", "ConnectTimeout=8"]


def git_rev(project):
    # The same command as add_version.py: what `cfg info` will report.
    return subprocess.check_output(
        ["git", "describe", "--always", "--dirty", "--abbrev=7"], cwd=project, text=True).strip()


def find_pio():
    pio = shutil.which("pio")
    if pio:
        return pio
    penv = pathlib.Path.home() / ".platformio" / "penv"
    for p in (penv / "Scripts" / "pio.exe", penv / "bin" / "pio"):
        if p.exists():
            return str(p)
    sys.exit("pio not found")


def main():
    ap = argparse.ArgumentParser(description="Flash a board on the bench server.")
    ap.add_argument("board", choices=BOARDS)
    ap.add_argument("--host", default=os.environ.get("HELM_BENCH"), help="user@address (default: $HELM_BENCH)")
    ap.add_argument("--project", type=pathlib.Path, default=HERE.parent, help="checkout to build (default: this one)")
    ap.add_argument("--no-build", action="store_true", help="flash the build that's there")
    ap.add_argument("--check", action="store_true", help="stop before anything on the board changes")
    args = ap.parse_args()
    if not args.host or args.host.startswith("-"):
        ap.error("no server: give --host user@address or set HELM_BENCH")

    project = args.project.resolve()
    rev = git_rev(project)
    if not args.no_build:
        subprocess.run([find_pio(), "run", "-s", "-d", str(project), "-e", args.board], check=True)

    image = project / ".pio" / "build" / args.board / "firmware.bin"
    if not image.exists():
        sys.exit(f"no build: {image}")
    data = image.read_bytes()
    # A stale build, or another board's, never reaches the server.
    for text, what in ((rev, "revision"), (args.board, "board name")):
        if text.encode() + b"\0" not in data:
            sys.exit(f"{image} doesn't contain this {what} ({text}): build again")
    print(f"{args.board} {rev}, {len(data)} bytes", flush=True)

    ssh = ["ssh", *SSH_OPTIONS, args.host]
    made = subprocess.run([*ssh, "mktemp -d /tmp/helm-flash.XXXXXX"], capture_output=True, text=True)
    remote = made.stdout.strip()
    if made.returncode or not remote.startswith("/tmp/helm-flash."):
        sys.exit(f"can't reach {args.host}: {made.stderr.strip()}")
    try:
        # Relative names: scp reads "C:" in a Windows path as a host.
        subprocess.run(["scp", "-q", *SSH_OPTIONS, "bench_remote.py", f"{args.host}:{remote}/"], cwd=HERE, check=True)
        subprocess.run(["scp", "-q", *SSH_OPTIONS, "firmware.bin", f"{args.host}:{remote}/"], cwd=image.parent, check=True)
        command = f"python3 -u {remote}/bench_remote.py {args.board} {remote}/firmware.bin {rev}"
        if args.check:
            command += " --check"
        return subprocess.run([*ssh, command]).returncode
    finally:
        subprocess.run([*ssh, f"rm -r {remote}"])


if __name__ == "__main__":
    sys.exit(main())
