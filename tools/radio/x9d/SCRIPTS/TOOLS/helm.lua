-- Helm settings from the radio (#76), Taranis X9D (212x64, mono).
--
-- EdgeTX tool script: copy SCRIPTS/TOOLS/helm.lua and the folder
-- SCRIPTS/TOOLS/HELM/ to the same place on the radio's SD card, then
-- SYS > Tools > "Helm". Talks S.Port, or CRSF when the radio has a CRSF
-- module. Protocol: .docs/architecture/radio-config.md.
--
-- The X9D has little Lua memory: one 22 KB script didn't compile, and
-- with every part loaded it ran out reading the settings. So the parts
-- in HELM/ compile one by one (EdgeTX keeps the .luac), and they're
-- loaded in two phases:
--   loading (wait, load, error screens): proto, cache, load; the screens
--     for this phase are drawn here
--   menu (menu, group, dialog screens):  proto, cache, draw, ui
--   proto.lua  bytes, chunks, the two links, requests and retries
--   cache.lua  the settings list on the SD card
--   load.lua   Info, the settings list from Helm, the values
--   draw.lua   formatting and the menu screens
--   ui.lua     keys, editing, save, drop
--
-- Keys: +/- move or change, ENTER edits or sends, EXIT cancels or backs
-- out. A change is set at once on the board, but kept over a reboot only
-- after "Save changes". Don't change settings while driving.
local toolName = "TNS|Helm|TNE"

local DIR = "/SCRIPTS/TOOLS/HELM/"

-- Everything the parts share.
local H = {
  screen = "wait", -- wait, load, error; menu, group, dialog
  status = "",     -- the load or error screen's text
  sel = 1, top = 1, menuSel = 1,
  meta = {},       -- the open group's settings: [id] = { name, type, kind, unit, flags, min, max, choices }
  vals = {},       -- [id] = raw u32
  unsaved = false,
}

local LOADING = { wait = true, load = true, error = true }

-- Runs HELM/<name>.lua with H; returns what it returns.
function H.use(name)
  collectgarbage()
  H.log("use " .. name)
  local chunk, err = loadScript(DIR .. name .. ".lua")
  if chunk == nil then error(name .. ".lua: " .. tostring(err)) end
  local part = chunk(H)
  collectgarbage()
  H.log("used " .. name)
  return part
end

-- Compiles every part once, while memory is emptiest: EdgeTX keeps the
-- .luac, and loading that later costs far less than compiling. Compiling
-- ui.lua at the switch to the menu, with the settings in memory, failed
-- on the X9D.
local function compile_all()
  local names = { "proto", "cache", "load", "draw", "ui" }
  for i = 1, #names do
    collectgarbage()
    local chunk, err = loadScript(DIR .. names[i] .. ".lua")
    if chunk == nil then error(names[i] .. ".lua: " .. tostring(err)) end
  end
  collectgarbage()
end

function H.loader()
  if H.L == nil then H.L = H.use("load") end
  return H.L
end

-- One line per step that loads or reads something, with the memory in
-- use, to /LOGS/helm.txt: when the radio hangs, the last line says where.
function H.log(text)
  local f = io.open("/LOGS/helm.txt", "a")
  if f == nil then return end
  io.write(f, getTime(), " ", math.floor(collectgarbage("count")), "k ", text, "\n")
  io.close(f)
end

function H.show_toast(text)
  H.toast = text
  H.toastAt = getTime()
end

local function draw_loading()
  lcd.clear()
  local W = H.W
  lcd.drawFilledRectangle(0, 0, W, 8)
  lcd.drawText(1, 0, "Helm " .. (H.info and H.info.board or ""), INVERS)
  lcd.drawText(W - 1, 1, H.link == "crsf" and "CRSF" or "S.Port", SMLSIZE + INVERS + RIGHT)
  if H.screen == "wait" then
    lcd.drawText(1, 20, "No telemetry from the receiver.")
    lcd.drawText(1, 30, "Is the boat on and bound?")
    lcd.drawText(1, 57, "EXIT: leave", SMLSIZE)
    return
  end
  lcd.drawText(1, 20, H.status)
  local p = H.progress
  if p then
    lcd.drawRectangle(1, 32, W - 2, 7)
    if p[2] > 0 then lcd.drawFilledRectangle(1, 32, math.floor((W - 2) * p[1] / p[2]), 7) end
    lcd.drawText(1, 42, p[1] .. " / " .. p[2] .. (H.P.tries() > 1 and ("  retry " .. H.P.tries()) or ""), SMLSIZE)
  end
  -- Lua memory in use: the X9D has little, this shows how close it gets.
  lcd.drawText(W - 1, 42, string.format("mem %dk", math.floor(collectgarbage("count"))), SMLSIZE + RIGHT)
  if H.screen == "error" then lcd.drawText(1, 57, "ENTER: try again  EXIT: leave", SMLSIZE) end
end

local function init()
  H.W = LCD_W or 212
  if crossfireTelemetryPush ~= nil and crossfireTelemetryPush() then
    H.link = "crsf"
  else
    H.link = "sport"
  end
  H.log("start")
  compile_all()
  H.P = H.use("proto")
  H.C = H.use("cache")
end

local function run(event)
  if LOADING[H.screen] then
    if H.U ~= nil then
      H.U, H.D = nil, nil
      collectgarbage()
      H.log("dropped draw, ui")
    end
    -- Work the menu phase left for this one, once its parts are gone.
    if H.pending ~= nil then
      local fn = H.pending
      H.pending = nil
      H.log("pending")
      fn()
    end
    if event == EVT_VIRTUAL_EXIT and H.screen ~= "load" then return 1 end
    if event == EVT_VIRTUAL_ENTER and H.screen == "error" then H.screen = "wait" end
  else
    if H.L ~= nil and not H.P.busy() then
      H.L = nil
      collectgarbage()
      H.log("dropped load")
    end
    if H.U == nil then
      H.D = H.use("draw")
      H.U = H.use("ui")
    end
    H.U.keys(event)
    if H.leave then return 1 end
  end
  if H.screen == "wait" and getRSSI() > 0 then H.loader().start() end
  H.P.poll()
  -- A full collection every run. Lua's own pace lets garbage grow to
  -- about as much again as what's live before it collects, and on the
  -- X9D Lua shares its memory with EdgeTX: the radio hung (not just the
  -- script) after a Drop changes and a group open. The "mem" figures
  -- then show what's live.
  collectgarbage()
  -- The menu parts load next run when poll() just finished loading.
  if LOADING[H.screen] or H.D == nil then draw_loading() else H.D.draw() end
  return 0
end

return { init = init, run = run }
