# Blackbox tools

For logs from the nexus_xr's blackbox (#43). The format is defined in
[lib/blackbox/hbb.h](../../lib/blackbox/hbb.h); how logging works is in
[.docs/architecture/logging.md](../../.docs/architecture/logging.md).

## Download a log

```
python tools/blackbox/download.py COM13 0 run1.hbb
```

Takes the serial port, the log's number in `log list` (0 is the oldest) and
the file to write. It fetches the log 256 KiB at a time with `log read`
(raw bytes between a `data` and an `end` line), checks each piece's CRC-32
and asks again if a piece is wrong. It runs at about 530 kB/s, so a
10-minute run (about 45 MB) takes about a minute and a half.
Needs pyserial. Stop logging first: `log read` refuses while a log is being
written.

## Read a log

`hbbdump` reads a log with the same C code the firmware writes it with
(`lib/blackbox/hbb.c`). Build it once:

```
gcc -O2 -Ilib/blackbox tools/blackbox/hbbdump.c lib/blackbox/hbb.c -o hbbdump
```

Then:

```
hbbdump run1.hbb                # header and summary
hbbdump run1.hbb -p             # also the params it was written with
hbbdump run1.hbb -o run1        # also run1_imu.csv and run1_state.csv
```

The summary includes:
- the IMU's sample rate as configured and as measured against the board's
  crystal
- every gap in the sample numbers, which means samples were lost
- how many records the board dropped because its buffer was full

`run1_imu.csv` has every sample: its number, when it was read, then
accelerometer (g) and gyro (deg/s) in the chip's axes. The rotation to the
boat's axes is in the header. Use the sample number and the measured rate
for time, not `tick_ms`: one read covers about 80 samples.

`run1_state.csv` has one row per servo frame:
- attitude
- the receiver's status and channels (raw)
- Pitch's mode and target
- the outputs (µs)
- the link: RSSI, link quality, SNR
