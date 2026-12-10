-- A fake Helm for heimdall-radio's workbench (#76): answers the radio
-- config protocol (.docs/architecture/radio-config.md) over a fake CRSF
-- link, so the GX15 script runs in the browser. Run as a prelude, before
-- the script (bench.json). Not the real thing: tests/radio/run_lua.py
-- runs the script against Helm's own protocol code; this is for looking.
--
-- A dozen settings, picked to show every kind of row: numbers with
-- units, a signed one, a choice, a port, a CLI-only one, a reboot-only
-- one. Replies come a few frames late, as over the air.
local band, rshift = bit32.band, bit32.rshift

local F_REBOOT, F_NO_RADIO = 1, 4
local U32, I32 = 0, 1
local NUM, BOOL, ENUM, PORT = 0, 1, 2, 3
local US, CDEG = 1, 3

-- name, type, kind, unit, flags, min, max, value, choices
local SETTINGS = {
  { "name", U32, ENUM, 0, 0, 0, 2, 1, "0=bench,1=boat,2=spare" },
  { "out0.src", U32, ENUM, 0, F_REBOOT, 0, 2, 1, "0=off,1=CH1,2=CH2" },
  { "out0.min", U32, NUM, US, 0, 800, 2200, 1000, "" },
  { "out0.center", U32, NUM, US, 0, 800, 2200, 1500, "" },
  { "out0.max", U32, NUM, US, 0, 800, 2200, 2000, "" },
  { "out0.fs", U32, ENUM, 0, 0, 0, 2, 0, "0=hold,1=no pulses,2=value" },
  { "out1.src", U32, ENUM, 0, F_REBOOT, 0, 2, 2, "0=off,1=CH1,2=CH2" },
  { "out1.min", U32, NUM, US, 0, 800, 2200, 1000, "" },
  { "out1.max", U32, NUM, US, 0, 800, 2200, 2000, "" },
  { "input.port", U32, PORT, 0, F_NO_RADIO + F_REBOOT, 0, 0, 0, "" },
  { "gps.port", U32, PORT, 0, F_REBOOT, 0, 0, 0xFF, "" },
  { "imu.level.pitch", I32, NUM, CDEG, F_REBOOT, -1000, 1000, 0, "" },
  { "att.tau", U32, NUM, 4, 0, 50, 5000, 500, "" },
  { "att.filter", U32, BOOL, 0, 0, 0, 1, 1, "" },
}
local UART, I2C = 0x0F, 0x01 -- ports A-D, and A

local vals, saved = {}, {}
for i, s in ipairs(SETTINGS) do vals[i - 1], saved[i - 1] = s[8], s[8] end
local unsaved = false

local function u16(t, v) t[#t + 1] = band(v, 0xFF); t[#t + 1] = band(rshift(v, 8), 0xFF) end
local function u32(t, v)
  u16(t, band(v, 0xFFFF))
  u16(t, band(rshift(v, 16), 0xFFFF))
end
local function str(t, s)
  t[#t + 1] = #s
  for i = 1, #s do t[#t + 1] = string.byte(s, i) end
end
local function signed(s, v)
  if s[2] == I32 and v >= 2147483648 then return v - 4294967296 end
  return v
end

-- The reply's status and body for request typ.
local function answer(typ, m)
  local function rd16(p) return m[p] + m[p + 1] * 256 end
  local out = { 0 }
  if typ == 0x01 then -- Info
    out[#out + 1] = 1; out[#out + 1] = 0; out[#out + 1] = unsaved and 1 or 0
    u16(out, #SETTINGS); out[#out + 1] = 240
    u16(out, UART); u16(out, I2C)
    str(out, "bench"); str(out, "fake-1")
  elseif typ == 0x02 then -- ParamMeta
    local id = rd16(5)
    local s = SETTINGS[id + 1]
    if s == nil then return { 8 } end
    u16(out, id)
    out[#out + 1] = s[2]; out[#out + 1] = s[3]; out[#out + 1] = s[4]; out[#out + 1] = s[5]
    u32(out, s[6]); u32(out, s[7]); u32(out, s[8])
    str(out, s[1]); str(out, s[9])
  elseif typ == 0x03 then -- Get
    local first, n = rd16(5), m[7]
    n = math.min(n, #SETTINGS - first)
    u16(out, first); out[#out + 1] = n
    for id = first, first + n - 1 do u32(out, vals[id]) end
  elseif typ == 0x04 then -- Set
    local id = rd16(5)
    local v = m[7] + m[8] * 256 + m[9] * 65536 + m[10] * 16777216
    local s = SETTINGS[id + 1]
    if s == nil then return { 8 } end
    if band(s[5], F_NO_RADIO) ~= 0 then return { 0x82 } end
    local sv = signed(s, v)
    if s[3] ~= PORT and (sv < s[6] or sv > s[7]) then return { 1 } end
    vals[id], unsaved = v, true
  elseif typ == 0x05 then -- Save
    for id, v in pairs(vals) do saved[id] = v end
    unsaved = false
  elseif typ == 0x06 then -- Revert
    for id, v in pairs(saved) do vals[id] = v end
    unsaved = false
  else
    return { 0x80 }
  end
  return out
end

local rx = {}       -- the request being put together
local outbox = {}   -- reply chunks, each { due, data }
local DELAY = 3     -- ticks before a reply chunk arrives

local function reply(m)
  local body = answer(m[2], m)
  local msg = { 1, m[2] + 0x80, m[3], #body }
  for i = 1, #body do msg[#msg + 1] = body[i] end
  local seq, pos, due = 0, 1, getTime() + DELAY
  repeat
    local c = { 0xEA, 0xC8, (pos == 1 and 0x80 or 0) + seq }
    for i = pos, math.min(pos + 56, #msg) do c[#c + 1] = msg[i] end
    outbox[#outbox + 1] = { due = due, data = c }
    pos, seq, due = pos + 57, (seq + 1) % 16, due + 1
  until pos > #msg
end

function crossfireTelemetryPush(cmd, data)
  if cmd == nil then return true end
  if cmd ~= 0x7A or data[1] ~= 0xC8 or data[2] ~= 0xEA then return true end
  if band(data[3], 0x80) ~= 0 then rx = {} end
  for i = 4, #data do rx[#rx + 1] = data[i] end
  if #rx >= 4 and #rx >= 4 + rx[4] then
    reply(rx)
    rx = {}
  end
  return true
end

function crossfireTelemetryPop()
  local c = outbox[1]
  if c == nil or getTime() < c.due then return nil end
  table.remove(outbox, 1)
  return 0x7B, c.data
end

function getRSSI() return 100, 45, 42 end
