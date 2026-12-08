# Radio scripts

EdgeTX Lua scripts that change Helm's settings from the radio (#76). One
set per radio, laid out as on the radio's SD card, so installing is a
copy into the same folders there.

| Radio | Script | Link | Status |
|---|---|---|---|
| Taranis X9D | `x9d/SCRIPTS/TOOLS/helm.lua` | S.Port (CRSF if it has a CRSF module) | bench-tested (EdgeTX 2.11.6, matek_h743) |
| RadioMaster GX15 | `gx15/SCRIPTS/TOOLS/helm.lua` | CRSF (internal ExpressLRS) | tested on the PC, not yet on the radio |

`radio-test/hcfgtest.lua` is the protocol's bench test, not a settings
screen.

Install: copy `SCRIPTS/TOOLS/helm.lua` and the folder
`SCRIPTS/TOOLS/HELM/` to `/SCRIPTS/TOOLS/` on the SD card, then SYS >
Tools > "Helm". The first start reads every setting's description and
keeps it in that folder (`helm_<board>.dat`); that takes about a minute
over S.Port (about 20 s over ExpressLRS), and happens again only after a
firmware update. On the GX15, restart the radio after copying over USB:
its ExpressLRS telemetry can stay off until then.

`helm.lua` only loads the parts in `HELM/`, in two phases (reading, then
the menu): the X9D ran out of memory compiling the script as one 22 KB
file, and again reading the settings with every part loaded. Keep each part small: the PC
test checks that each compiles in under 3/4 of the memory
`hcfgtest.lua` needs, which is known to compile on the X9D.

Test on the PC: `pip install lupa`, then `python tests/radio/run_lua.py`.
Protocol and design: `.docs/architecture/radio-config.md`.
