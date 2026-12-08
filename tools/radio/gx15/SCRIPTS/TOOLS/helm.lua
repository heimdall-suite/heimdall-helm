-- Helm settings from the radio (#76), RadioMaster GX15 (480x320 colour
-- touchscreen, internal ExpressLRS, EdgeTX 2.12 or later).
--
-- EdgeTX tool script: copy SCRIPTS/TOOLS/helm.lua and the folder
-- SCRIPTS/TOOLS/HELM/ to the same place on the radio's SD card, then
-- SYS > Tools > "Helm". Talks CRSF to the receiver. Protocol:
-- .docs/architecture/radio-config.md.
--
-- The parts in HELM/, all loaded at start (the GX15 has the memory):
--   proto.lua  bytes, chunks, CRSF, requests and retries
--   data.lua   Info, the settings list (kept on the SD card), the values
--   draw.lua   formatting and every screen; records where to tap
--   ui.lua     keys and taps, editing, save, drop
--
-- Roller or keys: move, ENTER edits or sends, EXIT cancels or backs out.
-- Touch: tap a row to open or edit it, drag to scroll, "<" backs out.
-- A change is set at once on the board, but kept over a reboot only
-- after "Save changes". Don't change settings while driving.
local toolName = "TNS|Helm|TNE"

local DIR = "/SCRIPTS/TOOLS/HELM/"

-- Everything the parts share.
local H = {
  screen = "wait", -- wait, load, error, menu, group, dialog
  status = "",     -- the load or error screen's text
  sel = 1, top = 1, menuSel = 1,
  meta = {},       -- [id] = { name, type, kind, unit, flags, min, max, choices }
  vals = {},       -- [id] = raw u32
  unsaved = false,
  hits = {},       -- this frame's tap targets: { x, y, w, h, fn }
}

local function use(name)
  local chunk, err = loadScript(DIR .. name .. ".lua")
  if chunk == nil then error(name .. ".lua: " .. tostring(err)) end
  return chunk(H)
end

function H.show_toast(text)
  H.toast = text
  H.toastAt = getTime()
end

local function init()
  H.crsf = crossfireTelemetryPush ~= nil and crossfireTelemetryPush() == true
  H.P = use("proto")
  H.A = use("data")
  H.D = use("draw")
  H.U = use("ui")
end

local function run(event, touchState)
  if not H.crsf then
    H.D.draw()
    if event == EVT_VIRTUAL_EXIT or event == EVT_VIRTUAL_ENTER then return 1 end
    return 0
  end
  H.U.input(event or 0, touchState)
  if H.leave then return 1 end
  if H.screen == "wait" and getRSSI() > 0 then H.A.start() end
  H.P.poll()
  H.D.draw()
  return 0
end

return { init = init, run = run }
