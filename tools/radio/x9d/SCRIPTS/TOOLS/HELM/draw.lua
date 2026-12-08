-- Helm settings, X9D: formatting and the screens (#76). Run by
-- ../helm.lua with the shared table.
local H = ...
local band = bit32.band

local D = {}

-- lib/params' numbers.
local F_REBOOT, F_NO_RADIO = 1, 4
local K_BOOL, K_ENUM, K_PORT = 1, 2, 3
local U_CDEG = 3
local UNITS = { [0] = "", " us", " mdps", "", " ms", " Hz", " mg", " dps" }

local ROWS = 6

-- An i32 setting's raw u32 as a signed number. On the X9D a u32 at 2^31
-- or above already reads negative (EdgeTX's integers are 32 bits); on a
-- PC it doesn't, so both are handled.
function D.signed(m, v)
  if m[2] == 1 and v >= 2147483648 then return v - 4294967296 end
  return v
end

-- The label for value v in a choice string "0=hold,1=no pulses", or nil.
local function choice_label(ch, v)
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
  if m[4] == U_CDEG then return string.format("%.2f deg", v / 100) end
  return string.format("%d", v) .. (UNITS[m[4]] or "")
end

local function fmt_value(m, v)
  if v == nil then return "---" end
  local kind = m[3]
  if kind == K_BOOL then return v ~= 0 and "on" or "off" end
  if kind == K_ENUM then return choice_label(m[8], v) or string.format("%d", v) end
  if kind == K_PORT then return v == 0xFF and "none" or string.char(65 + v) end
  return number(m, v)
end

local function title(text)
  lcd.drawFilledRectangle(0, 0, H.W, 8)
  lcd.drawText(1, 0, text, INVERS)
  lcd.drawText(H.W - 1, 1, H.link == "crsf" and "CRSF" or "S.Port", SMLSIZE + INVERS + RIGHT)
end

local function footer(text)
  if H.toast and getTime() - H.toastAt < 300 then text = H.toast end
  if H.P.busy() then text = "Sending..." end
  if text then lcd.drawText(1, 57, text, SMLSIZE) end
end

local function scroll(n)
  if H.sel < H.top then H.top = H.sel end
  if H.sel > H.top + ROWS - 1 then H.top = H.sel - ROWS + 1 end
  if H.top > math.max(1, n - ROWS + 1) then H.top = math.max(1, n - ROWS + 1) end
end

local function head()
  return "Helm " .. (H.info and H.info.board or "") .. (H.unsaved and " *" or "")
end

-- The bottom line for a setting: its range, and what's special about it.
local function hint(m)
  local s = ""
  if band(m[5], F_NO_RADIO) ~= 0 then
    s = "CLI only"
  elseif m[3] == 0 then
    s = number(m, m[6]) .. " to " .. number(m, m[7])
  end
  if band(m[5], F_REBOOT) ~= 0 then
    s = s .. (s ~= "" and ", " or "") .. "reboot to apply"
  end
  return s
end

local function draw_group()
  local ids, edit = H.group.ids, H.edit
  scroll(#ids)
  title(H.group.name .. (H.unsaved and " *" or ""))
  for i = H.top, math.min(#ids, H.top + ROWS - 1) do
    local y = 9 + (i - H.top) * 8
    local editing = edit and i == H.sel
    local name = H.meta[ids[i]][1]
    lcd.drawText(1, y, string.match(name, "^[^.]+%.(.+)$") or name, (i == H.sel and not editing) and INVERS or 0)
    local v = editing and edit.v or H.vals[ids[i]]
    lcd.drawText(H.W - 1, y, fmt_value(H.meta[ids[i]], v), RIGHT + (editing and (INVERS + BLINK) or 0))
  end
  footer(hint(H.meta[ids[H.sel]]))
end

function D.draw()
  lcd.clear()
  local screen = H.screen
  if screen == "menu" then
    local rows = H.U.menu_rows()
    scroll(#rows)
    title(head())
    for i = H.top, math.min(#rows, H.top + ROWS - 1) do
      lcd.drawText(1, 9 + (i - H.top) * 8, rows[i], i == H.sel and INVERS or 0)
    end
    -- Lua memory in use, as on the loading screen.
    footer(H.unsaved and "* unsaved changes" or string.format("mem %dk", math.floor(collectgarbage("count"))))
  elseif screen == "group" then
    draw_group()
  elseif screen == "dialog" then
    local d = H.dialog
    title(head())
    for i = 1, #d.text do lcd.drawText(1, 2 + i * 9, d.text[i]) end
    for i = 1, #d.options do
      lcd.drawText(8, 24 + i * 8, d.options[i][1], i == d.sel and INVERS or 0)
    end
    footer()
  end
end

return D
