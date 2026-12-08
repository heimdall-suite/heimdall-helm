"""Runs the radio scripts on the PC against a real Helm core (#76).

    pip install lupa
    python tests/radio/run_lua.py

The script runs in a fake EdgeTX: the screen is recorded as text, keys
are pressed by name, and S.Port and CRSF frames go to helm_sim (the real
lib/radio_cfg and lib/params, built here with gcc) and back. Every
scenario runs over both links, in Lua 5.2 and 5.3 (EdgeTX's Lua has been
both). Not part of CI: it needs lupa. Proves the script's logic and the
protocol, not EdgeTX's own key mapping or fonts: that takes the radio.
"""
import pathlib
import random
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
SCRIPTS = ROOT / "tools/radio/x9d/SCRIPTS"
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
            "tests/stubs/fake_flash.c", "tests/stubs/fake_rtos.c"]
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

    def close(self):
        self.p.stdin.write("q\n")
        self.p.stdin.flush()
        self.p.wait()


# Lua side of the fake radio. Python fills in the hooks.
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
LCD_W, LCD_H = 212, 64
INVERS, BLINK, RIGHT, SMLSIZE = 1, 2, 4, 8
EVT_VIRTUAL_ENTER, EVT_VIRTUAL_EXIT = 101, 102
-- As on a radio without a wheel: the same keys move and change.
EVT_VIRTUAL_PREV, EVT_VIRTUAL_NEXT = 103, 104
EVT_VIRTUAL_PREV_REPT, EVT_VIRTUAL_NEXT_REPT = 105, 106
EVT_VIRTUAL_INC, EVT_VIRTUAL_DEC = EVT_VIRTUAL_PREV, EVT_VIRTUAL_NEXT
EVT_VIRTUAL_INC_REPT, EVT_VIRTUAL_DEC_REPT = EVT_VIRTUAL_PREV_REPT, EVT_VIRTUAL_NEXT_REPT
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


class Radio:
    def __init__(self, lua_mod, helm, link, sd):
        self.helm, self.link, self.sd = helm, link, sd
        self.rssi = 100
        self.inbox = []
        self.lua = lua_mod.LuaRuntime(unpack_returned_tuples=True)
        py = self.lua.table_from({
            "rssi": lambda: self.rssi,
            "crsf_present": lambda: link == "c",
            "sport_push": self.sport_push, "sport_pop": self.sport_pop,
            "crsf_push": self.crsf_push, "crsf_pop": self.crsf_pop,
            "sd_root": lambda: sd,
        })
        self.lua.execute(FAKE, py)
        self.base = self.live()
        tool = self.lua.eval('loadScript("/SCRIPTS/TOOLS/helm.lua")')()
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
        if self.link != "c" or not self.inbox:
            return None
        return 0x7B, self.lua.table_from([0xEA, 0xC8] + self.inbox.pop(0))

    def step(self, event=0):
        self.lua.globals()["tick"](5)
        r = self.run_fn(event)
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
        """The inverted row text, title bar excluded."""
        for (y, x, s, f) in self.frame:
            if y > 8 and f & 1:
                return s
        return None

    def value_of(self, label):
        """The right-aligned value on the row with this label."""
        row = [t for t in self.frame if t[2] == label and t[1] == 1]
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

    def top(self):
        for _ in range(120):
            before = self.selected()
            self.key("PREV")
            if self.selected() == before:
                return


def scenario(lua_mod, exe, link, sd):
    helm = Helm(exe)
    try:
        run_scenario(lua_mod, helm, link, sd)
    finally:
        helm.p.kill()
        helm.p.wait()


def run_scenario(lua_mod, helm, link, sd):
    name = "S.Port" if link == "s" else "CRSF"
    r = Radio(lua_mod, helm, link, sd)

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
    check(name + ": port letters (" + str(r.value_of("port")) + ")", r.value_of("port") == "D")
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

    before = helm.metas
    helm.drop = 0.03
    r2 = Radio(lua_mod, helm, link, sd)
    r2.settle()
    check(name + ": second run uses the SD card", helm.metas == before)
    r2.go("out0")
    r2.key("ENTER")
    check(name + ": lossy link, value read back", r2.value_of("min") == "1001 us")
    helm.drop = 0.0

    # Leaving with unsaved changes asks.
    r2.go("min")
    r2.key("ENTER")
    r2.key("INC")
    r2.key("ENTER")
    r2.key("EXIT")
    r2.key("EXIT")
    check(name + ": leaving asks about unsaved", "There are unsaved changes." in r2.text() and not r2.left)
    r2.go("Leave unsaved")
    r2.key("ENTER")
    check(name + ": leave unsaved", r2.left)

    # Read again ignores the SD card.
    r3 = Radio(lua_mod, helm, link, sd)
    r3.settle()
    before = helm.metas
    r3.go("Read settings again")
    r3.key("ENTER")
    r3.settle()
    check(name + ": read again asks every setting", helm.metas - before >= 87)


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


def check_compile_sizes(lua_mod):
    """Every file compiles alone on the radio, so each must stay well under
    what hcfgtest.lua needs: PC numbers, only the ratio means anything."""
    ref = compile_peak(lua_mod, REFERENCE)
    for path in sorted(SCRIPTS.rglob("*.lua")):
        peak = compile_peak(lua_mod, path)
        check("compiles in %d%% of hcfgtest's memory: %s" % (100 * peak // ref, path.relative_to(SCRIPTS)),
              peak <= ref * 3 // 4)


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
    with tempfile.TemporaryDirectory() as out:
        exe = build_sim(out)
        check_compile_sizes(lua53)
        for mod in (lua52, lua53):
            for link in ("s", "c"):
                sd = pathlib.Path(out) / ("sd_" + mod.__name__.split(".")[-1] + link)
                shutil.copytree(SCRIPTS, sd / "SCRIPTS")
                print("==", mod.__name__.split(".")[-1], "S.Port" if link == "s" else "CRSF")
                scenario(mod, exe, link, str(sd))
    print("FAILED: %d" % failures if failures else "All radio script tests passed.")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
