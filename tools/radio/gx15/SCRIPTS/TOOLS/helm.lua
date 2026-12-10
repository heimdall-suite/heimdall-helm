-- Helm settings from the radio (#76), RadioMaster GX15 (480x320 colour
-- touchscreen, internal ExpressLRS, EdgeTX 2.12 or later).
--
-- EdgeTX tool script: copy SCRIPTS/TOOLS/helm.lua and the folder
-- SCRIPTS/TOOLS/HELM/ to the same place on the radio's SD card, then
-- SYS > Tools > "Helm". Talks CRSF to the receiver. Protocol:
-- .docs/architecture/radio-config.md.
--
-- The parts in HELM/, all loaded at start (the GX15 has the memory):
--   blocks.lua   the heimdall-radio UI blocks v2: a copy, see BLOCKS.md
--   proto.lua    bytes, chunks, CRSF, requests and retries
--   data.lua     Info, the settings list (kept on the SD card), the values
--   screens.lua  every screen, and what its rows and buttons do
--
-- Roller or keys: move, ENTER edits or sends, EXIT cancels or backs out.
-- Touch: tap a row to open or edit it, drag to scroll, "<" backs out;
-- a tap on a message at the top right dismisses it.
-- A change is set at once on the board, but kept over a reboot only
-- after "Save changes". Don't change settings while driving.
local toolName = "TNS|Helm|TNE"

local DIR = "/SCRIPTS/TOOLS/HELM/"

-- Everything the parts share.
local H = {
  screen = "wait", -- wait, load, error, menu, group
  status = "",     -- the load or error screen's text
  meta = {},       -- [id] = { name, type, kind, unit, flags, min, max, choices }
  vals = {},       -- [id] = raw u32
  unsaved = false,
}

local function use(name)
  local chunk, err = loadScript(DIR .. name .. ".lua")
  if chunk == nil then error(name .. ".lua: " .. tostring(err)) end
  return chunk(H)
end

local function init()
  H.crsf = crossfireTelemetryPush ~= nil and crossfireTelemetryPush() == true
  H.B = use("blocks")
  H.k = H.B.new()
  H.P = use("proto")
  H.A = use("data")
  H.S = use("screens")
end

local function run(event, touch)
  -- While a request is in flight, draw only: nothing to press.
  local busy = H.P.busy()
  H.k:frame(busy and 0 or event, touch)
  H.S.draw()
  H.k:done()
  if H.leave then return 1 end
  if H.crsf then
    if H.screen == "wait" and getRSSI() > 0 then H.A.start() end
    H.P.poll()
  end
  return 0
end

return { init = init, run = run }
