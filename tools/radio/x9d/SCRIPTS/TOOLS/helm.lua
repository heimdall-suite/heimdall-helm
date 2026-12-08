-- Helm settings from the radio (#76), Taranis X9D (212x64, mono).
--
-- EdgeTX tool script: copy SCRIPTS/TOOLS/helm.lua and the folder
-- SCRIPTS/TOOLS/HELM/ to the same place on the radio's SD card, then
-- SYS > Tools > "Helm". Talks S.Port, or CRSF when the radio has a CRSF
-- module. Protocol: .docs/architecture/radio-config.md.
--
-- This file only loads the parts in HELM/. The X9D can't compile one
-- large script: it ran out of memory at 22 KB. Each part compiles on
-- its own (EdgeTX keeps the compiled .luac), and the loading part is
-- dropped once the settings are read.
--   proto.lua  bytes, chunks, the two links, requests and retries
--   load.lua   Info, the settings list (SD card or Helm), the values
--   draw.lua   formatting and the screens
--   ui.lua     keys, editing, save, drop
--
-- Keys: +/- move or change, ENTER edits or sends, EXIT cancels or backs
-- out. A change is set at once on the board, but kept over a reboot only
-- after "Save changes". Don't change settings while driving.
local toolName = "TNS|Helm|TNE"

local DIR = "/SCRIPTS/TOOLS/HELM/"

-- Everything the parts share.
local H = {
  screen = "wait", -- wait, load, menu, group, dialog, error
  status = "",     -- the load or error screen's text
  sel = 1, top = 1, menuSel = 1,
  meta = {},       -- [id] = { name, type, kind, unit, flags, min, max, choices }
  vals = {},       -- [id] = raw u32
  unsaved = false,
}

-- Runs HELM/<name>.lua with H; returns what it returns.
function H.use(name)
  local chunk = loadScript(DIR .. name .. ".lua")
  local part = chunk(H)
  collectgarbage()
  return part
end

-- The loading part, loaded again when it's needed after being dropped.
function H.loader()
  if H.L == nil then H.L = H.use("load") end
  return H.L
end

function H.show_toast(text)
  H.toast = text
  H.toastAt = getTime()
end

local function init()
  H.W = LCD_W or 212
  if crossfireTelemetryPush ~= nil and crossfireTelemetryPush() then
    H.link = "crsf"
  else
    H.link = "sport"
  end
  H.P = H.use("proto")
  H.D = H.use("draw")
  H.U = H.use("ui")
end

local function run(event)
  H.U.keys(event)
  if H.leave then return 1 end
  if H.screen == "wait" and getRSSI() > 0 then H.loader().start() end
  H.P.poll()
  if H.L ~= nil and H.screen ~= "load" and not H.P.busy() then
    H.L = nil
    collectgarbage()
  end
  H.D.draw()
  return 0
end

return { init = init, run = run }
