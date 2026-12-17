# Radio scripts

EdgeTX Lua scripts that change Helm's settings from the radio (#76). One
set per radio, laid out as on the radio's SD card, so installing is a
copy into the same folders there.

| Radio | Script | Link | Status |
|---|---|---|---|
| Taranis X9D | `x9d/SCRIPTS/TOOLS/helm.lua` | S.Port (CRSF if it has a CRSF module) | bench-tested (EdgeTX 2.11.6, matek_h743) |
| RadioMaster GX15 | `gx15/SCRIPTS/TOOLS/helm.lua` | CRSF (internal ExpressLRS) | bench-tested (nexus_xr) |
| RadioMaster GX15 | `gx15/SCRIPTS/FUNCTIONS/helmtl.lua` (telemetry sensors) | CRSF | bench-tested (nexus_xr, 2026-12-13) |
| RadioMaster GX15 | `gx15/SCRIPTS/TOOLS/helmcal.lua` (compass calibration, #180) | CRSF | PC-tested, not yet on a radio |

`radio-test/hcfgtest.lua` is the protocol's bench test, not a settings
screen.

The GX15's screens are built from the UI blocks of
[heimdall-radio](https://github.com/heimdall-suite/heimdall-radio):
`gx15/SCRIPTS/TOOLS/HELM/blocks.lua` is a copy, pinned to the commit
`BLOCKS.md` next to it names (blocks v2). Change the blocks there, then
copy them here.

To see the GX15 script without a radio, run it in heimdall-radio's
workbench (a fake EdgeTX in the browser) against a fake Helm:
`bench/bench.json` puts the script on its SD card and runs
`bench/fake_helm.lua` first, which answers the protocol over a fake CRSF
link with a dozen settings. With heimdall-radio next to this repo:

    cd ../heimdall-radio/workbench
    npm install
    node server.js --config ../../heimdall-helm/tools/radio/bench/bench.json

then open http://localhost:5480 and pick `/SCRIPTS/TOOLS/helm.lua`.
The fake is for looking; `run_lua.py` tests the script against Helm's
own protocol code.

Install: copy `SCRIPTS/TOOLS/helm.lua` and the folder
`SCRIPTS/TOOLS/HELM/` to `/SCRIPTS/TOOLS/` on the SD card, then SYS >
Tools > "Helm". The first start reads every setting's description and
keeps it in that folder (`helm_<board>.dat`); that takes about a minute
over S.Port (about 20 s over ExpressLRS), and happens again only after a
firmware update. On the GX15, restart the radio after copying over USB:
its ExpressLRS telemetry can stay off until then.

Compass calibration (GX15, #180): copy `gx15/SCRIPTS/TOOLS/helmcal.lua`
next to `helm.lua` (it uses `HELM/blocks.lua` and `HELM/proto.lua`),
then SYS > Tools > "Helm compass". A step-by-step guide with no USB
cable: turn the boat every way, then one level turn, then check the
heading and save or drop. Only on a Helm whose Info has the RunAction
capability (a board with a compass port).

Telemetry sensors (GX15, CRSF, #43): copy
`gx15/SCRIPTS/FUNCTIONS/helmtl.lua` to `/SCRIPTS/FUNCTIONS/`, add a
Special Function to the model, "ON (always) > Lua Script > helmtl", and
let Telemetry > "Discover new sensors" find `Log` (0 off, 1 recording,
2 fault), `Flsh` (blackbox flash in use, %) and, once the compass is
calibrated, `MHdg` (compass heading, magnetic, degrees, #182). CRSF has
no frame for these, so Helm sends its own (0x7E) and the script makes
the sensors ([telemetry.md](../../.docs/architecture/telemetry.md)).
Over S.Port the same values are DIY sensors 0x5108, 0x5105 and 0x5107
without a script.

`helm.lua` only loads the parts in `HELM/`, in two phases (reading, then
the menu): the X9D ran out of memory compiling the script as one 22 KB
file, and again reading the settings with every part loaded. Keep each part small: the PC
test checks that each compiles in under 3/4 of the memory
`hcfgtest.lua` needs, which is known to compile on the X9D.

Test on the PC: `pip install lupa`, then `python tests/radio/run_lua.py`.
Protocol and design: `.docs/architecture/radio-config.md`.
