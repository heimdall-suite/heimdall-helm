-- Helm settings, GX15: every screen, and what its rows and buttons do
-- (#76). Run by ../helm.lua with the shared table; drawn with the
-- heimdall-radio blocks (blocks.lua, H.k), which also take the input.
local H = ...
local P, A, k = H.P, H.A, H.k
local band = bit32.band

local S = {}

-- lib/params' numbers.
local F_REBOOT, F_NO_RADIO = 1, 4
local K_NUMBER, K_BOOL, K_ENUM, K_PORT = 0, 1, 2, 3
local U_CDEG = 3
local UNITS = { [0] = "", " us", " mdps", "", " ms", " Hz", " mg", " dps" }

local menuList = { sel = 1 }
local groupList = { sel = 1 }
local dialog -- { sel, lines, buttons } while a question is open
local edit   -- the setting being changed: { id, m, old, v } or, for a list, { ..., list, labels, pick }

---------------------------------------------------------------- formatting

-- An i32 setting's raw u32 as a signed number. EdgeTX's integers may be
-- 32 bits, where a u32 at 2^31 or above already reads negative; on a PC
-- they're 64, so both are handled.
local function signed(m, v)
  if m.type == 1 and v >= 2147483648 then return v - 4294967296 end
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
  v = signed(m, v)
  if m.unit == U_CDEG then return string.format("%.2f deg", v / 100) end
  return string.format("%d", v) .. (UNITS[m.unit] or "")
end

local function fmt_value(m, v)
  if v == nil then return "---" end
  local kind = m.kind
  if kind == K_BOOL then return v ~= 0 and "on" or "off" end
  if kind == K_ENUM then return choice_label(m.choices, v) or string.format("%d", v) end
  if kind == K_PORT then return v == 0xFF and "none" or ("port " .. string.char(65 + v)) end
  return number(m, v)
end

-- A setting's name without its group: out0.min shows as "min".
local function label(m)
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

local function head()
  return "Helm " .. (H.info and H.info.board or "") .. (H.unsaved and " *" or "")
end

local function leave() H.leave = true end

---------------------------------------------------------------- actions

local function ask(lines, buttons)
  dialog = { sel = 1, lines = lines, buttons = buttons }
end

local function close(fn)
  return function()
    dialog = nil
    if fn then fn() end
  end
end

local function do_save(after)
  P.request(P.SAVE, {}, function()
    H.unsaved = false
    k:toast("Saved")
    if after then after() end
  end, function(s) k:toast("Save: " .. P.status_text(s)) end)
end

local function do_revert()
  P.request(P.REVERT, {}, function()
    H.unsaved = false
    A.load_values(function()
      H.screen = "menu"
      H.progress = nil
      k:toast("Changes dropped")
    end)
  end, function(s) k:toast("Drop: " .. P.status_text(s)) end)
end

local function menu_back()
  if not H.unsaved then
    leave()
    return
  end
  ask({ "There are unsaved changes.", "They're lost at a reboot." }, {
    { "Save, leave", close(function() do_save(leave) end) },
    { "Leave", close(leave) },
    { "Stay", close() } })
end

local function choice_values(ch)
  local out, pos = {}, 1
  while true do
    local s, e, num = string.find(ch, "(%d+)=", pos)
    if s == nil then return out end
    out[#out + 1] = tonumber(num)
    pos = e + 1
  end
end

-- The board's ports for this setting's transport (min: 0 UART, 1 I2C), and none.
local function port_values(m)
  local mask = m.min == 1 and H.info.i2c or H.info.uart
  local out = {}
  for i = 0, 15 do
    if band(mask, bit32.lshift(1, i)) ~= 0 then out[#out + 1] = i end
  end
  out[#out + 1] = 0xFF
  return out
end

-- Sends v for the setting being edited, unless it's unchanged.
local function send(v)
  local e = edit
  edit = nil
  -- v stays signed: bit32 sends a negative as its two's complement.
  -- Never `% 2^32`: with 32-bit integers that's a float.
  if v == signed(e.m, e.old) then return end
  P.request(P.SET, P.cat(P.u16(e.id), P.u32(v)), function()
    H.vals[e.id] = v
    H.unsaved = true
    if band(e.m.flags, F_REBOOT) ~= 0 then
      k:toast("Set: save, then reboot to apply")
    else
      k:toast("Set, not saved yet")
    end
  end, function(s) k:toast(P.status_text(s)) end)
end

local function start_edit(id)
  local m = H.meta[id]
  if band(m.flags, F_NO_RADIO) ~= 0 then
    k:toast("Set from the CLI only")
    return
  end
  local v = H.vals[id]
  local e = { id = id, m = m, old = v }
  if m.kind == K_BOOL then
    e.list = { 0, 1 }
  elseif m.kind == K_ENUM then
    e.list = choice_values(m.choices)
  elseif m.kind == K_PORT then
    e.list = port_values(m)
  end
  if e.list then
    e.labels, e.pick = {}, { idx = 1 }
    for i = 1, #e.list do
      e.labels[i] = fmt_value(m, e.list[i])
      if e.list[i] == v then e.pick.idx, e.current = i, i end
    end
  else
    e.v = signed(m, v)
  end
  edit = e
end

---------------------------------------------------------------- screens

local function progress_screen()
  local b = k:body()
  if H.screen == "wait" then
    k:title(head(), { back = leave, right = "CRSF" })
    k:text(b.x + 12, b.y + 24, "No telemetry from the receiver.")
    k:text(b.x + 12, b.y + 54, "Is the boat on and bound?")
    k:text(b.x + 12, b.y + 94, "Just came off USB? Restart the radio:", "dim")
    k:text(b.x + 12, b.y + 118, "its telemetry downlink can stay off until then.", "dim")
    k:footer("EXIT: leave")
    return
  end
  if H.screen == "error" then
    k:title(head(), { back = leave, right = "CRSF" })
    k:text(b.x + 12, b.y + 24, H.status)
    k:button({ x = b.x + 12, y = b.y + 70, w = 180, h = 48 }, "Try again", {
      primary = true, on = function() H.screen = "wait" end })
    k:footer("ENTER: try again   EXIT: leave")
    -- ENTER: the button has no focus of its own.
    k.keyfn = function(e)
      if e == EVT_VIRTUAL_ENTER then H.screen = "wait" return true end
      return false
    end
    return
  end
  k:title(head(), { right = "CRSF" })
  k:text(b.x + 12, b.y + 24, H.status)
  local p = H.progress
  if p then
    k:progress({ x = b.x + 12, y = b.y + 64, w = b.w - 24, h = 24 }, p[1], p[2])
    k:text(b.x + 12, b.y + 96, p[1] .. " / " .. p[2] .. (P.tries() > 1 and ("   retry " .. P.tries()) or ""), "dim")
  end
  k:footer(nil, P.busy() and "Sending..." or nil)
end

local function menu_screen()
  local groups = H.groups
  local n = #groups
  k:title(head(), { back = menu_back, right = "CRSF" })
  k:list(menuList, n + 3, function(i)
    if i <= n then
      local g = groups[i]
      return { g.name, tostring(#g.ids), nav = true, on = function()
        H.group = g
        H.screen = "group"
        groupList.sel, groupList.top = 1, 1
      end }
    elseif i == n + 1 then
      return { "Save changes", on = function()
        ask({ "Save all changes?", "Outputs may pause for 1-2 s." }, {
          { "Save", close(function() do_save() end) }, { "Cancel", close() } })
      end }
    elseif i == n + 2 then
      return { "Drop changes", on = function()
        ask({ "Drop all unsaved changes?", "The saved values come back." }, {
          { "Drop", close(do_revert) }, { "Cancel", close() } })
      end }
    end
    return { "Read settings again", on = function()
      H.noCache = true
      H.screen = "wait" -- helm.lua starts over
    end }
  end, { focus = dialog == nil })
  k:footer(H.unsaved and "* unsaved changes: Save keeps them over a reboot" or nil,
    P.busy() and "Sending..." or nil)
end

local function group_screen()
  local ids = H.group.ids
  local e = edit
  local numberEdit = e and not e.list
  k:title(H.group.name .. (H.unsaved and " *" or ""), {
    back = function()
      H.screen = "menu"
    end,
    right = numberEdit and hint(e.m) or nil,
  })
  k:list(groupList, #ids, function(i)
    local id = ids[i]
    local m = H.meta[id]
    local editing = e and e.id == id
    local v = (editing and not e.list) and e.v or H.vals[id]
    local cli = band(m.flags, F_NO_RADIO) ~= 0
    return { label(m) .. ((cli and not (i == groupList.sel)) and "  (CLI)" or ""), fmt_value(m, v),
      edit = editing, dim = cli,
      on = function()
        if editing then return end
        edit = nil
        start_edit(id)
      end }
  end, { focus = e == nil })
  if numberEdit then
    k:stepper({
      step = function(s)
        local lo, hi = signed(e.m, e.m.min), signed(e.m, e.m.max)
        e.v = math.max(lo, math.min(hi, e.v + s))
      end,
      cancel = function() edit = nil end,
      set = function() send(e.v) end,
    })
  else
    k:footer(hint(H.meta[ids[groupList.sel]]), P.busy() and "Sending..." or nil)
  end
  if e and e.list then
    k:choices(e.pick, label(e.m), e.labels, {
      current = e.current,
      pick = function(i) send(e.list[i]) end,
      cancel = function() edit = nil end,
    })
  end
end

function S.draw()
  if not H.crsf then
    k:title("Helm", { back = leave })
    local b = k:body()
    k:text(b.x + 12, b.y + 24, "This script talks CRSF:")
    k:text(b.x + 12, b.y + 54, "turn on the internal ExpressLRS module.")
    return
  end
  local screen = H.screen
  if screen == "menu" then
    menu_screen()
  elseif screen == "group" then
    group_screen()
  else
    progress_screen()
  end
  if dialog then k:dialog(dialog, dialog.lines, dialog.buttons, { cancel = close() }) end
end

return S
