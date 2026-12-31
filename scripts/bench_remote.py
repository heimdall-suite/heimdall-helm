"""bench_flash.py's half on the bench server. Needs python3-serial,
dfu-util and stm32flash; see .docs/bench.md.

In order: refuse if somebody is connected to the board, check that it is
the right board with nothing unsaved, save its settings to a file, `dfu`,
flash, and check that the new firmware answers with the same settings.
"""
import argparse
import json
import os
import pathlib
import subprocess
import sys
import time

import serial

BOARDS = {
    "matek_h743": {"dev": "/dev/helm-matek", "port": 4001, "usb_dfu": True},
    "nexus_xr": {"dev": "/dev/helm-nexus", "port": 4002, "usb_dfu": True},
    "afroflight32": {"dev": "/dev/helm-naze", "port": 4003, "usb_dfu": False},
}
FLASH_START = 0x08000000
BACKUPS = pathlib.Path.home() / "helm-bench" / "settings"


class Stop(Exception):
    pass


def request(ser, command, last, timeout):
    """Sends a cfg command; the JSON lines up to the one whose "t" is `last`."""
    ser.reset_input_buffer()
    ser.write(command.encode() + b"\r\n")
    lines, buf, end = [], b"", time.monotonic() + timeout
    while time.monotonic() < end:
        buf += ser.read(ser.in_waiting or 1)
        *full, buf = buf.split(b"\n")
        for raw in full:
            start = raw.find(b'{"t"')
            if start < 0:
                continue  # echo or prompt
            try:
                msg = json.loads(raw[start:])
            except ValueError:
                continue
            if msg["t"] == "error":
                raise Stop(f"`{command}`: the board answered {msg}")
            lines.append(msg)
            if msg["t"] == last:
                return lines
    return None


def read_board(dev):
    """(info, {name: value}), or None if it doesn't answer."""
    with serial.Serial(dev, 115200, timeout=0.2, exclusive=True) as ser:
        ser.write(b"\r\n")  # clears a half-typed line
        time.sleep(0.2)
        # The first command after opening can get lost.
        info = request(ser, "cfg info", "info", 2) or request(ser, "cfg info", "info", 2)
        if not info:
            return None
        reply = request(ser, "cfg params", "end", 8)
        if not reply:
            return None
        params = {m["name"]: m["value"] for m in reply if m["t"] == "param"}
        if len(params) != reply[-1]["n"]:
            raise Stop(f"expected {reply[-1]['n']} settings, got {len(params)}")
        return info[-1], params


def usb_path(dev):
    """The USB port a serial device sits on, e.g. "1-1.2"."""
    tty = os.path.basename(os.path.realpath(dev))
    p = pathlib.Path("/sys/class/tty", tty, "device").resolve()
    while not (p / "idVendor").exists():
        if p == p.parent:
            raise Stop(f"{dev} isn't a USB device")
        p = p.parent
    return p.name


def usb_id(path):
    try:
        d = pathlib.Path("/sys/bus/usb/devices", path)
        return f"{(d / 'idVendor').read_text().strip()}:{(d / 'idProduct').read_text().strip()}"
    except OSError:
        return None


def wait_for(what, check, timeout):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        value = check()
        if value:
            return value
        time.sleep(0.3)
    raise Stop(f"timed out waiting for {what}")


def clients(port):
    out = subprocess.check_output(["ss", "-Htn", "state", "established", f"sport = :{port}"], text=True)
    return [line.split()[-1] for line in out.splitlines() if line.strip()]


def preflight(board, dev, port):
    if not os.path.exists(dev):
        raise Stop(f"{dev} isn't there: unplugged, or in its bootloader")
    users = clients(port)
    if users:
        raise Stop(f"in use through port {port} by {', '.join(users)}: close that first")
    found = read_board(dev)
    if not found:
        raise Stop("the board doesn't answer `cfg info` and `cfg params`")
    info, params = found
    if info["board"] != board:
        raise Stop(f"{dev} is a {info['board']}, not a {board}")
    if info.get("unsaved") is not False:
        raise Stop("the board has unsaved settings: save or revert them first")
    return info, params


def flash(cfg, image, path):
    dev = cfg["dev"]
    with serial.Serial(dev, 115200, timeout=0.2, exclusive=True) as ser:
        ser.write(b"\r\n")
        time.sleep(0.2)
        ser.write(b"dfu\r\n")
        ser.flush()
        time.sleep(0.3)
    if cfg["usb_dfu"]:
        # By USB port: every STM32 bootloader has the same USB ID.
        wait_for(f"the bootloader on USB port {path}", lambda: usb_id(path) == "0483:df11", 15)
        time.sleep(0.5)  # udev sets the permissions
        run = subprocess.run(["dfu-util", "-d", "0483:df11", "-p", path, "-a", "0",
                              "-s", f"{FLASH_START:#x}:leave", "-D", image],
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=180)
        # Its exit code can be an error after `leave`, when the board is gone.
        ok = "File downloaded successfully" in run.stdout
    else:
        time.sleep(0.5)
        # -S: erase only what the image covers. Without it the whole chip
        # is erased, settings too.
        size = os.path.getsize(image)
        run = subprocess.run(["stm32flash", "-b", "115200", "-S", f"{FLASH_START:#x}:{size}",
                              "-w", image, "-v", "-g", f"{FLASH_START:#x}", dev],
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=180)
        ok = run.returncode == 0
    if not ok:
        print(run.stdout[-1500:])
        raise Stop("flashing failed; the board is probably still in its bootloader")


def after(dev):
    def check():
        try:
            return os.path.exists(dev) and read_board(dev)
        except (serial.SerialException, OSError):
            return None  # still coming up
    return wait_for("the new firmware to answer", check, 30)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("board", choices=BOARDS)
    ap.add_argument("image")
    ap.add_argument("rev")
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    cfg = BOARDS[args.board]

    info, before = preflight(args.board, cfg["dev"], cfg["port"])
    path = usb_path(cfg["dev"])
    print(f"on the bench: {info['board']} {info['fw']}, USB port {path}, {len(before)} settings, none unsaved")

    BACKUPS.mkdir(parents=True, exist_ok=True)
    backup = BACKUPS / f"{args.board}-{time.strftime('%Y%m%d-%H%M%S')}-{info['fw']}.json"
    backup.write_text(json.dumps(before, indent=1) + "\n")
    print(f"settings saved on the server: {backup}")
    if args.check:
        print("check only: not flashed")
        return

    print("flashing...")
    flash(cfg, args.image, path)
    info, now = after(cfg["dev"])
    if info["board"] != args.board or info["fw"] != args.rev:
        raise Stop(f"it answers as {info['board']} {info['fw']}, expected {args.board} {args.rev}")
    print(f"running: {info['board']} {info['fw']}")
    changed = [f"{n}: {v} -> {now.get(n, 'gone')}" for n, v in before.items() if now.get(n) != v]
    if changed:
        print("settings that differ from before (see the saved file):")
        print("\n".join(f"  {c}" for c in changed))
    else:
        print("settings unchanged")


if __name__ == "__main__":
    try:
        main()
    except (Stop, serial.SerialException, subprocess.TimeoutExpired) as e:
        sys.exit(f"STOPPED: {e}")
