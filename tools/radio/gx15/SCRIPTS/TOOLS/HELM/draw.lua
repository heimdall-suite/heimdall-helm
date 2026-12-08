-- Helm settings, GX15: formatting and every screen (#76). Run by
-- ../helm.lua with the shared table.
--
-- 480x320: a title bar, 7 rows of 36 px (big enough to tap), and a
-- footer for hints, or the step buttons while a number is edited. Each
-- frame records where to tap in H.hits; ui.lua looks taps up there.
-- Colours are the radio theme's, so the script looks like EdgeTX.
local H = ...
local band = bit32.band

local D = {}

-- lib/params' numbers.
local F_REBOOT, F_NO_RADIO = 1, 4
local K_NUMBER, K_BOOL, K_ENUM, K_PORT = 0, 1, 2, 3
local U_CDEG = 3
local UNITS = { [0] = "", " us", " mdps", "", " ms", " Hz", " mg", " dps" }

local W, HEAD_H, ROW_H, ROWS = 480, 32, 36, 7
local BODY_Y = HEAD_H + 2
local FOOT_Y = BODY_Y + ROWS * ROW_H -- 286
local LX = 12 -- labels
local RX = 462 -- right edge of values, clear of the scroll bar
D.ROW_H, D.ROWS, D.BODY_Y, D.FOOT_Y = ROW_H, ROWS, BODY_Y, FOOT_Y

local TEXT = COLOR_THEME_PRIMARY1 or 0
local LIGHT = COLOR_THEME_PRIMARY2 or 0 -- text on dark: title, selection
local HEAD = COLOR_THEME_SECONDARY1 or 0
local LINE = COLOR_THEME_SECONDARY2 or 0
local BG = COLOR_THEME_SECONDARY3 or 0
local FOCUS = COLOR_THEME_FOCUS or 0
local EDIT = COLOR_THEME_EDIT or 0
local DIM = COLOR_THEME_DISABLED or 0

local function hit(x, y, w, h, fn)
  H.hits[#H.hits + 1] = { x, y, w, h, fn }
end

-- An i32 setting's raw u32 as a signed number. EdgeTX's integers may be
-- 32 bits, where a u32 at 2^31 or above already reads negative; on a PC
-- they're 64, so both are handled.
function D.signed(m, v)
  if m.type == 1 and v >= 2147483648 then return v - 4294967296 end
  return v
end

-- The label for value v in a choice string "0=hold,1=no pulses", or nil.
function D.choice_label(ch, v)
  local pos = 1
  while true do
    local s, e, num, lab = string.find(ch, "(%d+)=([^,]*)", pos)
    if s == nil then return nil end
    if tonumber(num) == v then return lab end
    pos = e + 1
  end
end

local function number(m, v)
  v = D.signed(m, v)
  if m.unit == U_CDEG then return string.format("%.2f deg", v / 100) end
  return string.format("%d", v) .. (UNITS[m.unit] or "")
end

-- v is raw for every kind; a number's may also be signed already.
function D.fmt_value(m, v)
  if v == nil then return "---" end
  local kind = m.kind
  if kind == K_BOOL then return v ~= 0 and "on" or "off" end
  if kind == K_ENUM then return D.choice_label(m.choices, v) or string.format("%d", v) end
  if kind == K_PORT then return v == 0xFF and "none" or ("port " .. string.char(65 + v)) end
  return number(m, v)
end

-- A setting's name without its group: out0.min shows as "min".
function D.label(m)
  return string.match(m.name, "^[^.]+%.(.+)$") or m.name
end

-- The range, and what's special about a setting.
local function hint(m)
  local s = ""
  if band(m.flags, F_NO_RADIO) ~= 0 then
    s = "set from the CLI only"
  elseif m.kind == K_NUMBER then
    s = number(m, m.min) .. " to " .. number(m, m.max)
  end
  if band(m.flags, F_REBOOT) ~= 0 then
    s = s .. (s ~= "" and ", " or "") .. "reboot to apply"
  end
  return s
end

local function title(text, right)
  lcd.drawFilledRectangle(0, 0, W, HEAD_H, HEAD)
  local x = 10
  if H.screen ~= "wait" and H.screen ~= "load" then
    lcd.drawText(10, 6, "<", LIGHT + BOLD)
    hit(0, 0, 60, HEAD_H, H.U.back)
    x = 34
  end
  lcd.drawText(x, 6, text, LIGHT + BOLD)
  if right then lcd.drawText(W - 10, 8, right, LIGHT + SMLSIZE + RIGHT) end
end

local function footer(text)
  if H.toast and getTime() - H.toastAt < 300 then text = H.toast end
  if H.P.busy() then text = "Sending..." end
  lcd.drawLine(0, FOOT_Y, W - 1, FOOT_Y, SOLID, LINE)
  if text then lcd.drawText(LX, FOOT_Y + 8, text, TEXT) end
end

local function head()
  return "Helm " .. (H.info and H.info.board or "") .. (H.unsaved and " *" or "")
end

-- Keeps the selection on screen.
local function scroll(n)
  if H.sel < H.top then H.top = H.sel end
  if H.sel > H.top + ROWS - 1 then H.top = H.sel - ROWS + 1 end
  H.top = math.max(1, math.min(H.top, n - ROWS + 1))
end

local function scrollbar(n, top, y, rows, h)
  if n <= rows then return end
  local len = math.max(16, math.floor(h * rows / n))
  local pos = math.floor((h - len) * (top - 1) / (n - rows))
  lcd.drawFilledRectangle(W - 8, y, 4, h, LINE)
  lcd.drawFilledRectangle(W - 8, y + pos, 4, len, FOCUS)
end

-- One list row. state: nil, "sel" or "edit".
local function row(i, label, value, state, fn)
  local y = BODY_Y + (i - H.top) * ROW_H
  local col = TEXT
  if state then
    lcd.drawFilledRectangle(0, y, W - 10, ROW_H - 2, state == "edit" and EDIT or FOCUS)
    col = LIGHT
  end
  lcd.drawText(LX, y + 8, label, col)
  if value then lcd.drawText(RX, y + 8, value, col + RIGHT) end
  hit(0, y, W, ROW_H, fn)
end

local function progress_screen()
  title(head(), "CRSF")
  if H.screen == "wait" then
    lcd.drawText(LX, 60, "No telemetry from the receiver.", TEXT)
    lcd.drawText(LX, 90, "Is the boat on and bound?", TEXT)
    lcd.drawText(LX, 130, "Just came off USB? Restart the radio:", DIM)
    lcd.drawText(LX, 154, "its telemetry downlink can stay off until then.", DIM)
    footer("EXIT: leave")
    return
  end
  lcd.drawText(LX, 60, H.status, TEXT)
  local p = H.progress
  if p and H.screen == "load" then
    lcd.drawRectangle(LX, 100, W - 2 * LX, 24, LINE)
    if p[2] > 0 then lcd.drawFilledRectangle(LX + 2, 102, math.floor((W - 2 * LX - 4) * p[1] / p[2]), 20, FOCUS) end
    lcd.drawText(LX, 132, p[1] .. " / " .. p[2] .. (H.P.tries() > 1 and ("   retry " .. H.P.tries()) or ""), DIM)
  end
  if H.screen == "error" then
    lcd.drawFilledRectangle(LX, 110, 180, 44, FOCUS)
    lcd.drawText(LX + 90, 122, "Try again", LIGHT + CENTER)
    hit(LX, 110, 180, 44, H.U.retry)
    footer("ENTER: try again   EXIT: leave")
  else
    footer()
  end
end

local function draw_menu()
  local rows = H.U.menu_rows()
  scroll(#rows)
  title(head(), "CRSF")
  for i = H.top, math.min(#rows, H.top + ROWS - 1) do
    local r = rows[i]
    row(i, r[1], r[2], i == H.sel and "sel" or nil, function() H.U.tap_row(i) end)
  end
  scrollbar(#rows, H.top, BODY_Y, ROWS, ROWS * ROW_H - 2)
  footer(H.unsaved and "* unsaved changes: Save keeps them over a reboot" or nil)
end

-- Number editing: steps and Cancel / Set, in place of the footer.
local STEPS = { -100, -10, -1, 1, 10, 100 }
local function step_bar()
  lcd.drawFilledRectangle(0, FOOT_Y, W, 320 - FOOT_Y, LINE)
  for i = 1, #STEPS do
    local x = (i - 1) * 50
    local s = STEPS[i]
    lcd.drawRectangle(x + 2, FOOT_Y + 3, 46, 28, BG)
    lcd.drawText(x + 25, FOOT_Y + 8, (s > 0 and "+" or "") .. s, LIGHT + CENTER)
    hit(x, FOOT_Y, 50, 320 - FOOT_Y, function() H.U.step_edit(s) end)
  end
  lcd.drawText(345, FOOT_Y + 8, "Cancel", LIGHT + CENTER)
  hit(300, FOOT_Y, 90, 320 - FOOT_Y, H.U.cancel_edit)
  lcd.drawFilledRectangle(392, FOOT_Y + 3, 86, 28, FOCUS)
  lcd.drawText(435, FOOT_Y + 8, "Set", LIGHT + CENTER)
  hit(390, FOOT_Y, 90, 320 - FOOT_Y, H.U.send_edit)
end

-- A choice list over the group: tap or roll to one, ENTER sets it.
local POP_X, POP_Y, POP_W, POP_ROWS = 70, 40, 340, 6
D.POP_ROWS = POP_ROWS
local function choice_popup(e)
  hit(0, 0, W, 320, H.U.cancel_edit) -- outside the box: cancel
  local h = 34 + POP_ROWS * ROW_H + 4
  lcd.drawFilledRectangle(POP_X, POP_Y, POP_W, h, BG)
  lcd.drawRectangle(POP_X, POP_Y, POP_W, h, LINE, 2)
  lcd.drawFilledRectangle(POP_X, POP_Y, POP_W, 32, HEAD)
  lcd.drawText(POP_X + 12, POP_Y + 6, D.label(e.m), LIGHT + BOLD)
  hit(POP_X, POP_Y, POP_W, h, function() end) -- inside, between rows: nothing
  local n = #e.list
  if e.idx < e.top then e.top = e.idx end
  if e.idx > e.top + POP_ROWS - 1 then e.top = e.idx - POP_ROWS + 1 end
  for i = e.top, math.min(n, e.top + POP_ROWS - 1) do
    local y = POP_Y + 34 + (i - e.top) * ROW_H
    local col = TEXT
    if i == e.idx then
      lcd.drawFilledRectangle(POP_X + 2, y, POP_W - 14, ROW_H - 2, FOCUS)
      col = LIGHT
    end
    lcd.drawText(POP_X + 12, y + 8, D.fmt_value(e.m, e.list[i]), col)
    if e.list[i] == e.old then lcd.drawText(POP_X + POP_W - 20, y + 8, "now", col + SMLSIZE + RIGHT) end
    hit(POP_X, y, POP_W, ROW_H, function() H.U.pick(i) end)
  end
  if n > POP_ROWS then
    local bh = POP_ROWS * ROW_H
    local len = math.max(16, math.floor(bh * POP_ROWS / n))
    local pos = math.floor((bh - len) * (e.top - 1) / (n - POP_ROWS))
    lcd.drawFilledRectangle(POP_X + POP_W - 9, POP_Y + 34 + pos, 4, len, FOCUS)
  end
end

local function draw_group()
  local ids, e = H.group.ids, H.edit
  scroll(#ids)
  local right = nil
  if e and not e.list then right = hint(e.m) end
  title(H.group.name .. (H.unsaved and " *" or ""), right)
  for i = H.top, math.min(#ids, H.top + ROWS - 1) do
    local m = H.meta[ids[i]]
    local editing = e and e.id == ids[i]
    local state = editing and "edit" or (i == H.sel and "sel" or nil)
    local v = (editing and not e.list) and e.v or H.vals[ids[i]]
    local label = D.label(m)
    if band(m.flags, F_NO_RADIO) ~= 0 and not state then label = label .. "  (CLI)" end
    row(i, label, D.fmt_value(m, v), state, function() H.U.tap_row(i) end)
  end
  scrollbar(#ids, H.top, BODY_Y, ROWS, ROWS * ROW_H - 2)
  if e and not e.list then
    step_bar()
  else
    footer(hint(H.meta[ids[H.sel]]))
  end
  if e and e.list then choice_popup(e) end
end

local function draw_dialog()
  local d = H.dialog
  title(head())
  hit(0, 0, W, 320, function() end) -- the screen behind doesn't take taps
  local x, y, w, h = 40, 64, 400, 200
  lcd.drawFilledRectangle(x, y, w, h, BG)
  lcd.drawRectangle(x, y, w, h, LINE, 2)
  for i = 1, #d.text do lcd.drawText(x + 16, y + 4 + i * 28, d.text[i], TEXT) end
  local n = #d.options
  local bw = math.floor((w - 16) / n)
  for i = 1, n do
    local bx = x + 8 + (i - 1) * bw
    local col = TEXT
    if i == d.sel then
      lcd.drawFilledRectangle(bx + 2, y + h - 54, bw - 4, 44, FOCUS)
      col = LIGHT
    else
      lcd.drawRectangle(bx + 2, y + h - 54, bw - 4, 44, LINE)
    end
    lcd.drawText(bx + math.floor(bw / 2), y + h - 42, d.options[i][1], col + CENTER)
    hit(bx, y + h - 56, bw, 48, function() H.U.choose(i) end)
  end
  footer()
end

function D.draw()
  lcd.clear(BG)
  H.hits = {}
  if not H.crsf then
    title("Helm")
    lcd.drawText(LX, 60, "This script talks CRSF:", TEXT)
    lcd.drawText(LX, 90, "turn on the internal ExpressLRS module.", TEXT)
    return
  end
  local screen = H.screen
  if screen == "menu" then
    draw_menu()
  elseif screen == "group" then
    draw_group()
  elseif screen == "dialog" then
    draw_dialog()
  else
    progress_screen()
  end
end

return D
