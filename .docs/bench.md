# Bench server

The boards can sit on a Raspberry Pi's USB ports and be used over the
network: each CLI on a TCP port, and flashing with one command. Optional;
everything still works with a board on the PC's own USB.

| Board | Device on the Pi | CLI port |
|---|---|---|
| `matek_h743` | `/dev/helm-matek` | 4001 |
| `nexus_xr` | `/dev/helm-nexus` | 4002 |
| `afroflight32` | `/dev/helm-naze` | 4003 |

A CLI from the PC: `pio device monitor -p socket://<address>:4001`. One
connection per board: a new one takes over from the old.

**The ports have no password.** Whoever reaches them can change settings and
send `dfu`. Keep them on your own network, behind a firewall.

## Flashing

Set `HELM_BENCH` to `user@address` (or pass `--host`), with an SSH key that
asks for nothing:

```sh
python scripts/bench_flash.py matek_h743 --check   # all but the flashing
python scripts/bench_flash.py matek_h743
```

It builds, copies the image to the Pi, and there:

1. stops if somebody is connected to the board, if it's another board, or if
   it has unsaved settings;
2. saves the settings to `~/helm-bench/settings/` on the Pi;
3. sends `dfu` and flashes: `dfu-util`, picking the board by USB port since
   every STM32 bootloader has the same USB ID, or `stm32flash`;
4. checks that the new revision answers, and lists settings that changed.

`--project <checkout>` builds another worktree; `--no-build` flashes the
build that's there, if it is this revision's.

If flashing fails, the board is left in its bootloader: power-cycle it. If
the old firmware was already partly overwritten, start the bootloader with
the BOOT button and flash it from there.

## Setting up the Pi

Raspberry Pi OS Lite, and a proper 5 V / 3 A supply: with a weak one the
voltage dropped when boards were connected (`vcgencmd get_throttled` should
say `0x0`).

```sh
sudo apt install dfu-util stm32flash ser2net python3-serial
```

`/etc/udev/rules.d/60-helm-bench.rules`, with your own boards' serial numbers
(`ls /dev/serial/by-id`; the Naze32's is its USB-serial chip's):

```
SUBSYSTEM=="tty", ATTRS{idVendor}=="0483", ATTRS{serial}=="<serial>", SYMLINK+="helm-matek"
SUBSYSTEM=="tty", ATTRS{idVendor}=="0483", ATTRS{serial}=="<serial>", SYMLINK+="helm-nexus"
SUBSYSTEM=="tty", ATTRS{idVendor}=="10c4", ATTRS{serial}=="<serial>", SYMLINK+="helm-naze"
SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="0483", ATTR{idProduct}=="df11", MODE="0660", GROUP="plugdev"
```

`/etc/ser2net.yaml`, one block per board:

```yaml
connection: &matek
    accepter: tcp,4001
    connector: serialdev,/dev/helm-matek,115200n81,local
    options:
      kickolduser: true
```
