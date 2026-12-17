-- Helm telemetry sensors over CRSF (#43). CRSF has no frame for Helm's
-- own values, so Helm sends them in its own frame, 0x7E (Helm 0xC8 to
-- the radio 0xEA): a format version (1), then per value a sensor ID
-- (2 bytes) and a value (4 bytes, signed), little-endian. This script
-- turns each known ID into an EdgeTX sensor with setTelemetryValue(),
-- so it works like any other: logical switches, widgets, callouts.
-- The IDs are the ones Helm uses on S.Port (lib/telemetry/sport.c).
--
-- Install: copy to /SCRIPTS/FUNCTIONS/ on the SD card, then in the
-- model's Special Functions add "ON (always) > Lua Script > helmtl".
-- Then Telemetry > Discover new sensors finds Log, Flsh and, on a board
-- with a calibrated compass, MHdg.

local FRAME = 0x7E
local VERSION = 1

-- id = { name, unit, precision }. EdgeTX units: 0 raw, 13 percent,
-- 20 degrees.
local SENSORS = {
  [0x5105] = { "Flsh", 13, 0 }, -- blackbox flash in use, %
  [0x5107] = { "MHdg", 20, 2 }, -- compass heading, magnetic, centidegrees (#182)
  [0x5108] = { "Log", 0, 0 },   -- blackbox: 0 off, 1 recording, 2 fault
}

-- Signed 32-bit from four bytes, little-endian. The top byte is signed
-- first, so this holds with 32-bit integers too (the X9D's Lua).
local function i32(d, i)
  local top = d[i + 3]
  if top >= 128 then top = top - 256 end
  return d[i] + d[i + 1] * 256 + d[i + 2] * 65536 + top * 16777216
end

local function handle(data)
  if #data < 3 or data[1] ~= 0xEA or data[2] ~= 0xC8 or data[3] ~= VERSION then
    return
  end
  local i = 4
  while i + 5 <= #data do
    local id = data[i] + data[i + 1] * 256
    local s = SENSORS[id]
    if s then
      setTelemetryValue(id, 0, 0, i32(data, i + 2), s[2], s[3], s[1])
    end
    i = i + 6
  end
end

local function run()
  local cmd, data = crossfireTelemetryPop()
  while cmd ~= nil do
    if cmd == FRAME and data then
      handle(data)
    end
    cmd, data = crossfireTelemetryPop()
  end
end

return { run = run }
