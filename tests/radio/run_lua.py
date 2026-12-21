"""Runs the radio scripts on the PC against a real Helm core (#76).

    pip install lupa
    python tests/radio/run_lua.py

Each radio's script runs in a fake EdgeTX: the screen is recorded as
text, keys are pressed (and the GX15's screen tapped) by name, and S.Port
and CRSF frames go to helm_sim (the real lib/radio_cfg and lib/params,
built here with gcc) and back. The same scenario runs for every radio,
over each link it speaks, in Lua 5.2 and 5.3 (EdgeTX's Lua has been
both). Proves the scripts' logic and the protocol, not EdgeTX's own key
mapping, fonts or layout: that takes the radio.
"""
import pathlib
import random
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
# Known to compile on the X9D (2026-12-07); helm.lua as one 22 KB file
# didn't: "not enough memory" before it ran.
REFERENCE = ROOT / "tools/radio-test/hcfgtest.lua"

failures = 0


def check(what, ok):
    global failures
    print(("  ok   " if ok else " FAIL  ") + what)
    if not ok:
        failures += 1


def build_sim(out):
    exe = str(pathlib.Path(out) / "helm_sim.exe")
    srcs = ["tests/radio/helm_sim.c", "lib/radio_cfg/radio_cfg.c", "lib/params/params.c",
            "tests/stubs/fake_flash.c", "tests/stubs/fake_rtos.c",
            "tests/stubs/fake_radio_actions.c"]
    incs = ["tests/stubs", "lib/radio_cfg", "lib/params", "lib/supervisor", "lib/pipeline"]
    subprocess.run(["gcc", "-std=gnu11", "-O2", *("-I" + str(ROOT / i) for i in incs),
                    *(str(ROOT / s) for s in srcs), "-o", exe], check=True)
    return exe


class Helm:
    """helm_sim behind a link: chunks in, reply chunks queued."""

    def __init__(self, exe):
        self.p = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.drop = 0.0  # share of reply chunks lost on the way
        self.requests = 0
        self.metas = 0  # ParamMeta requests, retries included
        self.dropped = 0

    def send(self, link, chunk):
        if chunk[0] & 0x80:
            self.requests += 1
            if len(chunk) > 2 and chunk[2] == 0x02:
                self.metas += 1
        self.p.stdin.write(link + " " + bytes(chunk).hex() + "\n")
        self.p.stdin.flush()
        out = []
        while True:
            line = self.p.stdout.readline().strip()
            if line == ".":
                return out
            if random.random() >= self.drop:
                out.append(list(bytes.fromhex(line)))
            else:
                self.dropped += 1

    def close(self):
        self.p.stdin.write("q\n")
        self.p.stdin.flush()
        self.p.wait()


# Lua side of the fake radio. Python fills in the hooks; each radio
# adds its screen and keys (below).
FAKE = r"""
local py = ...
if bit32 == nil then -- 5.3 without compat; a string, so 5.2 never parses it
  bit32 = load([[return {
    band = function(a, b) return a & b end,
    bor = function(a, b) return a | b end,
    lshift = function(a, n) return (a << n) & 0xFFFFFFFF end,
    rshift = function(a, n) return (a & 0xFFFFFFFF) >> n end,
  }]])()
end
EVT_VIRTUAL_ENTER, EVT_VIRTUAL_EXIT = 101, 102
EVT_VIRTUAL_PREV, EVT_VIRTUAL_NEXT = 103, 104
EVT_VIRTUAL_PREV_REPT, EVT_VIRTUAL_NEXT_REPT = 105, 106
local now = 0
function getTime() return now end
function tick(n) now = now + n end
function getRSSI() return py.rssi() end
local frame = {}
function frame_take() local f = frame; frame = {}; return f end
lcd = {
  clear = function() frame = {} end,
  drawText = function(x, y, t, f) frame[#frame + 1] = { x, y, tostring(t), f or 0 } end,
  drawFilledRectangle = function() end,
  drawRectangle = function() end,
  drawLine = function() end,
}
function sportTelemetryPush(phys, prim, app, value)
  if phys == nil then return true end
  return py.sport_push(phys, prim, app, value)
end
function sportTelemetryPop() return py.sport_pop() end
function crossfireTelemetryPush(cmd, data)
  if cmd == nil then return py.crsf_present() end
  return py.crsf_push(cmd, data)
end
function crossfireTelemetryPop()
  local cmd, data = py.crsf_pop()
  return cmd, data
end
local real = io
local root = py.sd_root()
io = {
  open = function(p, m) return real.open(root .. p, m) end,
  read = function(f, n) return f:read(n) end,
  write = function(f, ...) return f:write(...) end,
  close = function(f) return f:close() end,
}
function loadScript(p) return assert(loadfile(root .. p)) end
"""

# Taranis X9D: 212x64 mono; +/- keys move and change. Selection is
# INVERS (1), values are RIGHT (4).
X9D_LUA = r"""
LCD_W, LCD_H = 212, 64
INVERS, BLINK, RIGHT, SMLSIZE = 1, 2, 4, 8
EVT_VIRTUAL_INC, EVT_VIRTUAL_DEC = EVT_VIRTUAL_PREV, EVT_VIRTUAL_NEXT
EVT_VIRTUAL_INC_REPT, EVT_VIRTUAL_DEC_REPT = EVT_VIRTUAL_PREV_REPT, EVT_VIRTUAL_NEXT_REPT
"""

# RadioMaster GX15: 480x320 colour touchscreen; the roller moves and
# changes. Text on a selection is COLOR_THEME_PRIMARY2: 1 here, as INVERS
# is on the X9D. Each colour is its own bit, so a test can tell them apart.
GX15_LUA = r"""
LCD_W, LCD_H = 480, 320
COLOR_THEME_PRIMARY2, BLINK, RIGHT, SMLSIZE, BOLD, CENTER = 1, 2, 4, 8, 16, 32
COLOR_THEME_PRIMARY1, COLOR_THEME_SECONDARY1, COLOR_THEME_SECONDARY2 = 256, 512, 1024
COLOR_THEME_SECONDARY3, COLOR_THEME_FOCUS, COLOR_THEME_EDIT = 2048, 4096, 8192
COLOR_THEME_DISABLED, SOLID = 16384, 0
EVT_VIRTUAL_INC, EVT_VIRTUAL_DEC = EVT_VIRTUAL_NEXT, EVT_VIRTUAL_PREV
EVT_VIRTUAL_INC_REPT, EVT_VIRTUAL_DEC_REPT = EVT_VIRTUAL_NEXT_REPT, EVT_VIRTUAL_PREV_REPT
EVT_TOUCH_FIRST, EVT_TOUCH_BREAK, EVT_TOUCH_SLIDE, EVT_TOUCH_TAP = 201, 202, 203, 204
"""

RADIOS = {
    "x9d": dict(scripts=ROOT / "tools/radio/x9d/SCRIPTS", lua=X9D_LUA, links="sc", title_h=8, label_x=1,
                port_d="D", leave="Leave unsaved", compile_check=True),
    "gx15": dict(scripts=ROOT / "tools/radio/gx15/SCRIPTS", lua=GX15_LUA, links="c", title_h=32, label_x=12, button=512 | 16,
                 port_d="port D", leave="Leave", compile_check=False),
}


class Radio:
    def __init__(self, lua_mod, helm, link, sd, radio, tool="helm.lua"):
        self.helm, self.link, self.sd, self.radio = helm, link, sd, radio
        self.rssi = 100
        self.inbox = []
        self.answers_held = False  # CRSF: replies wait, as on a slow link
        self.lua = lua_mod.LuaRuntime(unpack_returned_tuples=True)
        py = self.lua.table_from({
            "rssi": lambda: self.rssi,
            "crsf_present": lambda: link == "c",
            "sport_push": self.sport_push, "sport_pop": self.sport_pop,
            "crsf_push": self.crsf_push, "crsf_pop": self.crsf_pop,
            "sd_root": lambda: sd,
        })
        self.lua.execute(FAKE, py)
        self.lua.execute(radio["lua"])
        self.base = self.live()
        tool = self.lua.eval('loadScript("/SCRIPTS/TOOLS/' + tool + '")')()
        self.run_fn = tool["run"]
        tool["init"]()
        self.events = {k: self.lua.globals()["EVT_VIRTUAL_" + k] for k in
                       ["ENTER", "EXIT", "PREV", "NEXT", "INC", "DEC", "INC_REPT", "DEC_REPT"]}
        self.frame = []
        self.left = False
        self.steps = 0
        self.peak = 0  # KB of live Lua memory the script adds (64-bit PC: about twice the radio's)

    # S.Port: a frame's data ID is chunk bytes 1-2, the value bytes 3-6.
    def sport_push(self, phys, prim, app, value):
        assert phys == 0x0D and prim == 0x60, (phys, prim)
        value &= 0xFFFFFFFF
        chunk = [app & 0xFF, app >> 8] + list(value.to_bytes(4, "little"))
        for c in self.helm.send("s", chunk):
            c = c + [0] * (6 - len(c))
            self.inbox.append((0x1B, 0x32, c[0] | c[1] << 8, int.from_bytes(bytes(c[2:6]), "little")))
        return True

    def sport_pop(self):
        if self.link != "s" or not self.inbox:
            return None
        return self.inbox.pop(0)

    def crsf_push(self, cmd, data):
        d = [data[i + 1] for i in range(len(data))]
        assert cmd == 0x7A and d[:2] == [0xC8, 0xEA], (cmd, d)
        for c in self.helm.send("c", d[2:]):
            self.inbox.append(c)
        return True

    def crsf_pop(self):
        if self.link != "c" or self.answers_held or not self.inbox:
            return None
        return 0x7B, self.lua.table_from([0xEA, 0xC8] + self.inbox.pop(0))

    def step(self, event=0, touch=None):
        self.lua.globals()["tick"](5)
        r = self.run_fn(event, self.lua.table_from(touch) if touch else None)
        self.steps += 1
        if self.steps % 10 == 0:
            self.peak = max(self.peak, self.live() - self.base)
        self.frame = sorted((t[2], t[1], t[3], t[4]) for t in self.lua.globals()["frame_take"]().values())
        if r == 1:
            self.left = True

    def live(self):
        return self.lua.eval("(function() collectgarbage() return (collectgarbage('count')) end)()")

    def key(self, name, settle=True):
        self.step(self.events[name])
        if settle:
            self.settle()

    def settle(self, limit=20000):
        """Runs until no request is in flight and nothing is waiting."""
        for _ in range(limit):
            self.step()
            if "try again" in self.text() or (not self.inbox and "Sending..." not in self.text() and not self.loading()):
                self.step()
                return
        raise RuntimeError("never settled: " + self.text())

    def loading(self):
        return any(s.startswith(("Asking", "Reading")) for s in self.lines())

    def lines(self):
        return [t[2] for t in sorted(self.frame, key=lambda t: (t[0], t[1]))]

    def text(self):
        return " | ".join(self.lines())

    def selected(self):
        """The inverted row text, title bar excluded; on the GX15, else
        the focused button (bold in its own colour: a popup's)."""
        for (y, x, s, f) in self.frame:
            if y > self.radio["title_h"] and f & 1 and ("button" not in self.radio or x == self.radio["label_x"]):
                return s
        if "button" in self.radio:
            for (y, x, s, f) in self.frame:
                if f & self.radio["button"] == self.radio["button"]:
                    return s
        return None

    def value_of(self, label):
        """The right-aligned value on the row with this label."""
        row = [t for t in self.frame if t[2] == label and t[1] == self.radio["label_x"]]
        if not row:
            return None
        y = row[0][0]
        vals = [t[2] for t in self.frame if t[0] == y and t[3] & 4]
        return vals[0] if vals else None

    def go(self, label):
        """Moves the cursor onto the row `label`, from the top."""
        if self.selected() != label:
            self.top()
        for _ in range(120):
            if self.selected() == label:
                return
            self.key("NEXT")
        raise RuntimeError("no row " + label + ": " + self.text())

    def tap(self, label):
        """Taps the text `label` (GX15)."""
        at = [t for t in self.frame if t[2] == label]
        if not at:
            raise RuntimeError("nothing to tap: " + label + ": " + self.text())
        y, x = at[0][0], at[0][1]
        g = self.lua.globals()
        self.step(g["EVT_TOUCH_FIRST"], {"x": x + 2, "y": y + 4})
        self.step(g["EVT_TOUCH_TAP"], {"x": x + 2, "y": y + 4})
        self.settle()

    def drag(self, dy):
        """Drags a finger dy pixels down the screen, in 12-pixel slides (GX15)."""
        g = self.lua.globals()
        self.step(g["EVT_TOUCH_FIRST"], {"x": 200, "y": 150})
        for _ in range(abs(dy) // 12):
            self.step(g["EVT_TOUCH_SLIDE"], {"x": 200, "y": 150, "slideX": 0, "slideY": 12 if dy > 0 else -12})
        self.step(g["EVT_TOUCH_BREAK"], {"x": 200, "y": 150})
        self.settle()

    def top(self):
        for _ in range(120):
            before = self.selected()
            self.key("PREV")
            if self.selected() == before:
                return


def scenario(lua_mod, exe, link, sd, radio):
    helm = Helm(exe)
    try:
        run_scenario(lua_mod, helm, link, sd, radio)
        if radio is RADIOS["gx15"]:
            touch_scenario(lua_mod, helm, link, sd, radio)
    finally:
        helm.p.kill()
        helm.p.wait()
    if radio is RADIOS["gx15"]:
        helm = Helm(exe)  # a new board: the fake compass starts uncalibrated
        try:
            compass_scenario(lua_mod, helm, link, sd, radio)
        finally:
            helm.p.kill()
            helm.p.wait()


def run_scenario(lua_mod, helm, link, sd, radio):
    name = "S.Port" if link == "s" else "CRSF"
    r = Radio(lua_mod, helm, link, sd, radio)

    r.rssi = 0
    r.step()
    r.step()
    check(name + ": no telemetry, no request", "No telemetry" in r.text() and helm.requests == 0)

    r.rssi = 100
    r.settle()
    check(name + ": first run reads every setting", helm.metas >= 87)
    print("       the script's peak live memory in the first load: %.0f KB (PC)" % r.peak)
    check(name + ": settings list on the SD card", (pathlib.Path(sd) / "SCRIPTS/TOOLS/HELM/helm_sim.dat").exists())
    rows = r.lines()
    check(name + ": menu shows groups", "general" in rows and "gps" in rows)
    check(name + ": title has the board", any("Helm sim" in s for s in rows))

    r.go("out0")
    r.key("ENTER")
    check(name + ": group out0", r.value_of("min") == "1000 us" and r.value_of("src") == "CH1")
    r.go("min")
    r.key("ENTER")
    for _ in range(3):
        r.key("INC")
    check(name + ": editing shows the new value", r.value_of("min") == "1003 us")
    r.key("ENTER")
    check(name + ": set", r.value_of("min") == "1003 us" and "not saved" in r.text())
    check(name + ": unsaved mark", any(s.startswith("out0 *") for s in r.lines()))

    r.go("max")
    r.key("ENTER")
    r.key("EXIT")
    check(name + ": EXIT cancels an edit", r.value_of("max") == "2000 us")

    r.go("fs")
    r.key("ENTER")
    r.key("INC")
    r.key("INC")
    r.key("ENTER")
    check(name + ": enum", r.value_of("fs") == "value")

    r.go("center")
    r.key("ENTER")
    r.key("DEC")
    for _ in range(40):
        r.step(r.events["DEC_REPT"])
    r.settle()
    v = r.value_of("center")
    check(name + ": held key speeds up (" + str(v) + ")", v is not None and int(v.split()[0]) < 1400)
    r.key("EXIT")

    r.key("EXIT")
    r.top()
    r.go("imu")
    r.key("ENTER")
    r.go("level.pitch")
    r.key("ENTER")
    for _ in range(150):
        r.step(r.events["DEC"])
    r.settle()
    r.key("ENTER")
    check(name + ": negative i32 (" + str(r.value_of("level.pitch")) + ")", r.value_of("level.pitch") == "-1.50 deg")
    check(name + ": reboot-only hint", "reboot" in r.text())

    r.key("EXIT")
    r.top()
    r.go("input")
    r.key("ENTER")
    r.go("port")
    r.key("ENTER")
    check(name + ": not from the radio", "CLI only" in r.text())
    r.key("EXIT")

    r.go("gps")
    r.key("ENTER")
    r.go("port")
    r.key("ENTER")
    r.key("INC")
    r.key("ENTER")
    check(name + ": port letters (" + str(r.value_of("port")) + ")", r.value_of("port") == radio["port_d"])
    r.key("EXIT")

    # Drop: every change comes back.
    r.go("Drop changes")
    r.key("ENTER")
    check(name + ": drop asks first", "Drop all unsaved changes?" in r.text())
    r.key("ENTER")
    r.settle()
    check(name + ": dropped", "Changes dropped" in r.text() and not any("*" in s for s in r.lines()))
    r.top()
    r.go("out0")
    r.key("ENTER")
    check(name + ": value back after drop", r.value_of("min") == "1000 us")

    # Set and save; then a second run uses the SD card and sees the value.
    r.go("min")
    r.key("ENTER")
    r.key("INC")
    r.key("ENTER")
    r.key("EXIT")
    r.go("Save changes")
    r.key("ENTER")
    r.key("ENTER")
    r.settle()
    check(name + ": saved", "Saved" in r.text() and not any("*" in s for s in r.lines()))
    r.key("EXIT")
    check(name + ": leaves when nothing is unsaved", r.left)

    # Seeded here, so a new setting elsewhere doesn't move which chunks
    # are lost. A lost chunk costs the whole reply (about 15 on S.Port);
    # 2% loses one in about a quarter of the tries, so the retries run,
    # and all five tries fail about once in a thousand blocks.
    random.seed(name)
    before = helm.metas
    helm.dropped = 0
    helm.drop = 0.02
    r2 = Radio(lua_mod, helm, link, sd, radio)
    r2.settle()
    check(name + ": second run uses the SD card", helm.metas == before)
    r2.go("out0")
    r2.key("ENTER")
    check(name + ": lossy link, value read back (" + str(helm.dropped) + " chunks lost)",
          r2.value_of("min") == "1001 us" and helm.dropped > 0)
    helm.drop = 0.0

    # Leaving with unsaved changes asks.
    r2.go("min")
    r2.key("ENTER")
    r2.key("INC")
    r2.key("ENTER")
    r2.key("EXIT")
    r2.key("EXIT")
    check(name + ": leaving asks about unsaved", "There are unsaved changes." in r2.text() and not r2.left)
    r2.go(radio["leave"])
    r2.key("ENTER")
    check(name + ": leave unsaved", r2.left)

    # Read again ignores the SD card.
    r3 = Radio(lua_mod, helm, link, sd, radio)
    r3.settle()
    before = helm.metas
    r3.go("Read settings again")
    r3.key("ENTER")
    r3.settle()
    check(name + ": read again asks every setting", helm.metas - before >= 87)


def touch_scenario(lua_mod, helm, link, sd, radio):
    """The GX15 by touch only: open, scroll, edit with the step buttons
    and a choice list, back out."""
    r = Radio(lua_mod, helm, link, sd, radio)
    r.settle()
    r.drag(-36 * 30)
    check("touch: dragging up scrolls to the end", "Read settings again" in r.lines())
    r.drag(36 * 30)
    check("touch: dragging down scrolls back", "general" in r.lines())
    r.tap("out0")
    v0 = r.value_of("min")
    check("touch: a tap opens a group (" + str(v0) + ")", v0 is not None and v0.endswith(" us"))
    want = "%d us" % (int(v0.split()[0]) + 9)
    r.tap("min")
    r.tap("+10")
    r.tap("-1")
    check("touch: step buttons (" + str(r.value_of("min")) + ")", r.value_of("min") == want)
    r.tap("Set")
    check("touch: Set sends", r.value_of("min") == want and "not saved" in r.text())
    r.tap("fs")
    check("touch: a choice list opens", "now" in r.lines())
    r.tap("no pulses")
    check("touch: a tapped choice is set", r.value_of("fs") == "no pulses")
    r.tap("<")
    r.tap("<")
    check("touch: < with unsaved changes asks", "There are unsaved changes." in r.text())
    r.tap("Stay")
    check("touch: Stay stays", not r.left and "general" in r.lines())
    r.go("Drop changes")
    r.key("ENTER")
    r.tap("Drop")
    check("touch: dropped", "Changes dropped" in r.text())
    r.tap("<")
    check("touch: < leaves", r.left)


def compass_scenario(lua_mod, helm, link, sd, radio):
    """helmcal.lua, the compass wizard (#180), against the fake compass
    (tests/stubs/fake_radio_actions.c: each status read turns it 25 %
    further)."""
    r = Radio(lua_mod, helm, link, sd, radio, tool="helmcal.lua")
    r.settle()

    def until(what, limit=400):
        for _ in range(limit):
            if what in r.text():
                return True
            r.step()
        return False

    check("compass: the intro reads the compass", until("Compass: 49.0 uT, not calibrated"))
    check("compass: no level turn before a calibration", "Level turn only" not in r.lines())

    r.tap("Start")
    check("compass: Start collects", "Sectors" in r.lines())
    r.tap("Stop")
    check("compass: Stop asks", "Stop here?" in r.lines())
    r.tap("Stop")
    check("compass: stopped, back at the start", "Start" in r.lines() and "Sectors" not in r.lines())

    r.tap("Start")
    check("compass: a step shows the sectors", until("25 %, 75 needed"))
    r.tap("Finish")
    check("compass: finishing early says why, on its own screen",
          "1/3 Not accepted" in r.lines() and "75 % of the sectors are needed." in r.lines())

    r.tap("Start over")
    check("compass: all sectors", until("100 %, 75 needed"))
    check("compass: the fit as it goes", until("field 48.2 uT, fit 1.4 %"))
    r.tap("Finish")
    check("compass: calibrated, with the fit",
          "Calibrated." in r.lines() and any("Field 48.2 uT" in s and "1.4 %" in s for s in r.lines()))
    check("compass: unsaved marked", any(s.endswith(" *") for s in r.lines()))

    r.tap("Level turn")
    check("compass: the level turn", until("Turned") and until("Off level 0.6 uT"))
    r.tap("Finish")
    check("compass: a level turn finished early is refused, with why",
          "2/3 Not accepted *" in r.lines() and "turn until all 12 boxes are filled." in r.lines())
    r.tap("Turn again")
    check("compass: and turned again", until("Turned") and until("Off level 0.6 uT"))
    check("compass: turned all the way", until("100 %"))
    # A double tap over a slow link: the second comes before the answer.
    actions = []
    helm_send = helm.send

    def slow_send(to, chunk):
        if chunk[0] & 0x80 and chunk[2] == 0x11:
            actions.append(chunk[5])
        return helm_send(to, chunk)

    y, x = next((t[0], t[1]) for t in r.frame if t[2] == "Finish")
    helm.send = slow_send
    r.answers_held = True
    for _ in range(2):
        r.step(r.lua.globals()["EVT_TOUCH_FIRST"], {"x": x + 2, "y": y + 4})
        r.step(r.lua.globals()["EVT_TOUCH_TAP"], {"x": x + 2, "y": y + 4})
        for _ in range(4):
            r.step()
    r.answers_held = False
    r.settle()
    helm.send = helm_send
    check("compass: a double tap finishes once (%s)" % actions, actions == [5])
    check("compass: heading to check", "3/3 Check the heading *" in r.lines() and until("123"))

    r.key("EXIT")
    check("compass: leaving unsaved asks", "The calibration isn't saved." in r.lines())
    r.tap("Stay")
    r.tap("Save")
    check("compass: saved", any("Saved" in s for s in r.lines()) and not any(s.endswith(" *") for s in r.lines()))
    r.tap("Leave")
    check("compass: leaves", r.left)

    r = Radio(lua_mod, helm, link, sd, radio, tool="helmcal.lua")
    r.settle()
    check("compass: once calibrated, a level turn alone", until("calibrated") and "Level turn only" in r.lines())
    r.key("EXIT")
    check("compass: nothing unsaved, EXIT leaves", r.left)


def check_blocks_copy():
    """The GX15's blocks.lua is heimdall-radio's at the commit BLOCKS.md
    names. Needs heimdall-radio checked out: next to this repo, or where
    HEIMDALL_RADIO points (CI)."""
    import os
    import re
    radio = pathlib.Path(os.environ.get("HEIMDALL_RADIO", ROOT.parent / "heimdall-radio"))
    helm = ROOT / "tools/radio/gx15/SCRIPTS/TOOLS/HELM"
    commit = re.search(r"commit\s+([0-9a-f]{7,40})", (helm / "BLOCKS.md").read_text(encoding="utf-8")).group(1)
    if not (radio / ".git").exists():
        print("  --   blocks.lua copy not checked: no heimdall-radio at %s" % radio)
        return
    r = subprocess.run(["git", "-C", str(radio), "show", commit + ":blocks/blocks.lua"], capture_output=True)
    if r.returncode != 0:
        check("blocks.lua: heimdall-radio has commit " + commit, False)
        return
    norm = lambda b: b.replace(b"\r\n", b"\n")
    check("blocks.lua is heimdall-radio's at " + commit,
          norm(r.stdout) == norm((helm / "blocks.lua").read_bytes()))


def compile_peak(lua_mod, path):
    """Bytes Lua needs to compile a file, found with a memory limit."""
    src = path.read_text(encoding="utf-8")
    lo, hi = 0, 1 << 21
    while hi - lo > 512:
        mid = (lo + hi) // 2
        lua = lua_mod.LuaRuntime(max_memory=mid)
        try:
            lua.eval("function(s) return assert(load(s)) and 1 end")(src)
            hi = mid
        except Exception:
            lo = mid
    return hi - lua_mod.LuaRuntime(max_memory=1 << 24).get_memory_used()


def check_compile_sizes(lua_mod, scripts):
    """Every file compiles alone on the X9D, so each must stay well under
    what hcfgtest.lua needs: PC numbers, only the ratio means anything."""
    ref = compile_peak(lua_mod, REFERENCE)
    for path in sorted(scripts.rglob("*.lua")):
        peak = compile_peak(lua_mod, path)
        check("compiles in %d%% of hcfgtest's memory: %s" % (100 * peak // ref, path.relative_to(scripts)),
              peak <= ref * 3 // 4)


def sensors_scenario(lua_mod):
    """The GX15's function script (#43): frame 0x7E becomes sensors."""
    lua = lua_mod.LuaRuntime(unpack_returned_tuples=True)
    frames = [
        (0x7B, [0xEA, 0xC8, 1, 2, 3]),  # radio config: not this script's
        (0x7E, [0xEA, 0xC8, 1, 0x05, 0x51, 42, 0, 0, 0, 0x08, 0x51, 0xFE, 0xFF, 0xFF, 0xFF,
                0x99, 0x99, 1, 0, 0, 0, 0x07, 0x51, 0x39, 0x30, 0, 0]),  # flash, log, an unknown ID, heading
        (0x7E, [0xEA, 0xC8, 2, 0x05, 0x51, 7, 0, 0, 0]),  # another version: ignored
    ]
    queue = list(frames)
    got = []

    def pop():
        if not queue:
            return None
        cmd, data = queue.pop(0)
        return cmd, lua.table_from({i + 1: b for i, b in enumerate(data)})

    def set_value(sid, sub, inst, value, unit, prec, name):
        got.append((sid, sub, inst, value, unit, prec, name))
        return True

    g = lua.globals()
    g.crossfireTelemetryPop = pop
    g.setTelemetryValue = set_value
    path = ROOT / "tools/radio/gx15/SCRIPTS/FUNCTIONS/helmtl.lua"
    script = lua.execute(path.read_text())
    script["run"]()
    want = [(0x5105, 0, 0, 42, 13, 0, "Flsh"), (0x5108, 0, 0, -2, 0, 0, "Log"),
            (0x5107, 0, 0, 12345, 20, 2, "MHdg")]
    check("helmtl: 0x7E values become sensors, the rest ignored (%s)" % got, got == want)
    check("helmtl: the queue is read to its end", not queue)


def main():
    try:
        import lupa
        from lupa import lua52, lua53
    except ImportError:
        print("needs lupa: pip install lupa")
        return 1
    if not shutil.which("gcc"):
        print("gcc not found")
        return 1
    random.seed(1)
    for mod in (lua52, lua53):
        sensors_scenario(mod)
    with tempfile.TemporaryDirectory() as out:
        exe = build_sim(out)
        check_blocks_copy()
        for rname, radio in RADIOS.items():
            if radio["compile_check"]:
                check_compile_sizes(lua53, radio["scripts"])
            for mod in (lua52, lua53):
                for link in radio["links"]:
                    sd = pathlib.Path(out) / ("sd_" + rname + mod.__name__.split(".")[-1] + link)
                    shutil.copytree(radio["scripts"], sd / "SCRIPTS")
                    print("==", rname, mod.__name__.split(".")[-1], "S.Port" if link == "s" else "CRSF")
                    scenario(mod, exe, link, str(sd), radio)
    print("FAILED: %d" % failures if failures else "All radio script tests passed.")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
