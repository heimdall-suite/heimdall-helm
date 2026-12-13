"""Downloads a blackbox log from the board over the USB CLI (#43).

    python tools/blackbox/download.py COM13 0 run1.hbb

Arguments: the board's serial port, the log's number in `log list` (0 =
oldest) and the file to write. Asks for the log 256 KiB at a time with
`log read`, which answers with a `data <offset> <len>` line, len raw bytes
and an `end <crc>` line; checks each piece's CRC-32 and asks again if it's
wrong. Needs pyserial. Read the file with hbbdump (tools/blackbox/README.md).
"""
import re
import sys
import time
import zlib

import serial

CHUNK = 262144


def command(port, text, until, timeout=5.0):
    port.reset_input_buffer()
    port.write(text.encode() + b"\r\n")
    buf = b""
    end = time.time() + timeout
    while time.time() < end:
        # Whatever has come, without waiting out the timeout for a full read.
        buf += port.read(max(1, port.in_waiting))
        if until in buf:
            # The rest of the line it's on.
            while not buf.endswith(b"\n") and time.time() < end:
                buf += port.read(max(1, port.in_waiting))
            return buf.decode(errors="replace")
    raise TimeoutError(f"no answer to {text!r}")


def log_size(port, index):
    text = command(port, "log list", b"free")
    m = re.search(rf"^\s*{index}: id=\d+ bytes=(\d+)", text, re.M)
    if not m:
        raise SystemExit(f"no log {index}:\n{text}")
    return int(m.group(1))


def read_piece(port, index, offset, length, timeout=5.0):
    port.reset_input_buffer()
    port.write(f"log read {index} {offset} {length}\r\n".encode())
    buf = b""
    end = time.time() + timeout

    def more():
        nonlocal buf
        if time.time() > end:
            raise TimeoutError("no answer to log read")
        buf += port.read(max(1, port.in_waiting))

    # The data line: text before the bytes, so its first match is it.
    data_line = re.compile(rb"data (\d+) (\d+)\r\n")
    while not data_line.search(buf):
        if b"log read:" in buf or b"no chip" in buf or b"being written" in buf:
            while not buf.endswith(b"\n"):
                more()
            raise SystemExit(buf.decode(errors="replace").strip())
        more()
    m = data_line.search(buf)
    if int(m.group(1)) != offset or int(m.group(2)) != length:
        raise ValueError("wrong piece")
    start = m.end()
    # The bytes, then the whole end line after them.
    while len(buf) < start + length or b"\n" not in buf[start + length:]:
        more()
    data = buf[start:start + length]
    tail = buf[start + length:].strip()
    if not tail.startswith(b"end ") or tail == b"end bad" or int(tail.split()[1], 16) != zlib.crc32(data):
        raise ValueError("bad piece")
    return data


def main():
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    name, index, path = sys.argv[1], int(sys.argv[2]), sys.argv[3]
    with serial.Serial(name, 115200, timeout=0.05) as port:
        port.write(b"\r\n")
        time.sleep(0.2)
        size = log_size(port, index)
        started = time.time()
        with open(path, "wb") as out:
            offset = 0
            retries = 0
            while offset < size:
                length = min(CHUNK, size - offset)
                for attempt in range(5):
                    try:
                        out.write(read_piece(port, index, offset, length))
                        break
                    except (ValueError, TimeoutError):
                        if attempt == 4:
                            raise
                        retries += 1
                offset += length
                rate = offset / 1024 / max(time.time() - started, 0.001)
                print(f"\r{offset // 1024} / {size // 1024} kB, {rate:.0f} kB/s", end="", flush=True)
    print(f"\n{path}: {size} bytes" + (f", {retries} pieces asked for again" if retries else ""))


if __name__ == "__main__":
    main()
