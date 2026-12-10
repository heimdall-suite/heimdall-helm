-- Helm settings, GX15: every screen, and what its rows and buttons do
-- (#76). Run by ../helm.lua with the shared table; drawn with the
-- heimdall-radio blocks v2 (blocks.lua: H.B, the kit H.k), which also
-- take the input.
local H = ...
local P, A, B, k = H.P, H.A, H.B, H.k
local L = B.layout
local band = bit32.band

local S = {}

-- lib/params' numbers.
local F_REBOOT, F_NO_RADIO = 1, 4
local K_NUMBER, K_BOOL, K_ENUM, K_PORT = 0, 1, 2, 3
local U_CDEG = 3
local UNITS = { [0] = "", " us", " mdps", "", " ms", " Hz", " mg", " dps" }

local menuList = B.list(0)
local groupList = B.list(0)
local dialog -- { lines, buttons } while a question is open
local edit   -- the setting being changed: { id, m, old, num } or, for a list, { ..., list, ch }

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

local function busy() return P.busy() and "Sending..." or nil end

local function leave() H.leave = true end

---------------------------------------------------------------- actions

local function ask(lines, buttons)
  dialog = { lines = lines, buttons = buttons }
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
    k:toast("Saved", "ok")
    if after then after() end
  end, function(s) k:toast("Save: " .. P.status_text(s), "warn") end)
end

local function do_revert()
  P.request(P.REVERT, {}, function()
    H.unsaved = false
    A.load_values(function()
      H.screen = "menu"
      H.progress = nil
      k:toast("Changes dropped", "ok")
    end)
  end, function(s) k:toast("Drop: " .. P.status_text(s), "warn") end)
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
      k:toast("Set: save, then reboot to apply", "ok")
    else
      k:toast("Set, not saved yet", "ok")
    end
  end, function(s) k:toast(P.status_text(s), "warn") end)
end

local function start_edit(id)
  local m = H.meta[id]
  if band(m.flags, F_NO_RADIO) ~= 0 then
    k:toast("Set from the CLI only", "warn")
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
    local labels, current = {}, nil
    for i = 1, #e.list do
      labels[i] = fmt_value(m, e.list[i])
      if e.list[i] == v then current = i end
    end
    e.ch = B.choice(labels, current)
  else
    e.num = B.number({ value = signed(m, v), min = signed(m, m.min), max = signed(m, m.max),
      fmt = function(x) return number(m, x) end })
  end
  edit = e
end

---------------------------------------------------------------- screens

-- Lines of text on a card at the top of the body ({ s } is dimmed);
-- returns the card's inside below them.
local function message(body, lines)
  local t = k.t
  local inner = k:card(L.inset(body, t.gap))
  local lh = k:lineH(t.font) + 8
  for i, s in ipairs(lines) do
    local o
    if type(s) == "table" then s, o = s[1], { color = t.dim } end
    k:text({ x = inner.x, y = inner.y + (i - 1) * lh, w = inner.w, h = lh }, s, o)
  end
  return { x = inner.x, y = inner.y + #lines * lh, w = inner.w, h = inner.h - #lines * lh }
end

local function wait_screen()
  local body, foot = k:page(head(), { back = leave, right = "CRSF" })
  message(body, {
    "No telemetry from the receiver.",
    "Is the boat on and bound?",
    "",
    { "Just came off USB? Restart the radio:" },
    { "its telemetry downlink can stay off until then." } })
  k:footer(foot, "EXIT: leave")
end

local function error_screen()
  local body, foot = k:page(head(), { back = leave, right = "CRSF" })
  local rest = message(body, { H.status })
  k:button({ x = rest.x + k.t.pad, y = rest.y + k.t.gap, w = 180, h = 48 }, "Try again", {
    on = function() H.screen = "wait" end })
  k:footer(foot, "ENTER: try again   EXIT: leave")
end

local function load_screen()
  local body, foot = k:page(head(), { right = "CRSF" })
  local t = k.t
  local p = H.progress
  local rest = message(body, { H.status })
  if p then
    k:progress({ x = rest.x + t.pad, y = rest.y + t.gap, w = rest.w - 2 * t.pad, h = 24 }, p[1], p[2])
    k:text({ x = rest.x, y = rest.y + 36, w = rest.w, h = 30 },
      p[1] .. " / " .. p[2] .. (P.tries() > 1 and ("   retry " .. P.tries()) or ""), { color = t.dim })
  end
  k:footer(foot, nil, busy())
end

local function menu_screen()
  local groups = H.groups
  local n = #groups
  local body, foot = k:page(head(), { back = menu_back, right = "CRSF" })
  menuList.n = n + 3
  k:list(menuList, body, function(i)
    if i <= n then
      local g = groups[i]
      return { g.name, tostring(#g.ids), nav = true, on = function()
        H.group = g
        H.screen = "group"
        groupList.n = #g.ids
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
  end)
  k:footer(foot, H.unsaved and "* unsaved: Save keeps them over a reboot" or nil, busy())
end

local function group_screen()
  local ids = H.group.ids
  local e = edit
  local body, foot = k:page(H.group.name .. (H.unsaved and " *" or ""), {
    back = function() H.screen = "menu" end,
    right = (e and e.num) and hint(e.m) or nil,
  })
  groupList.n = #ids
  k:list(groupList, body, function(i)
    local id = ids[i]
    local m = H.meta[id]
    local editing = e and e.id == id
    local v = (editing and e.num) and e.num:text() or fmt_value(m, H.vals[id])
    local cli = band(m.flags, F_NO_RADIO) ~= 0
    return { label(m) .. ((cli and i ~= groupList.sel) and "  (CLI)" or ""), v,
      edit = editing, dim = cli,
      on = function()
        if editing then return end
        edit = nil
        start_edit(id)
      end }
  end)
  if e and e.num then
    k:stepper(e.num, foot, {
      cancel = function() edit = nil end,
      set = function() send(e.num.value) end,
    })
  else
    k:footer(foot, hint(H.meta[ids[groupList.sel]]), busy())
  end
  if e and e.ch then
    k:choices(e.ch, {
      title = label(e.m),
      pick = function(i) send(e.list[i]) end,
      cancel = function() edit = nil end,
    })
  end
end

local function no_crsf_screen()
  local body, foot = k:page("Helm", { back = leave })
  message(body, { "This script talks CRSF:", "turn on the internal ExpressLRS module." })
  k:footer(foot, "EXIT: leave")
end

function S.draw()
  local screen = H.screen
  if not H.crsf then
    no_crsf_screen()
  elseif screen == "menu" then
    menu_screen()
  elseif screen == "group" then
    group_screen()
  elseif screen == "wait" then
    wait_screen()
  elseif screen == "error" then
    error_screen()
  else
    load_screen()
  end
  if dialog then k:dialog(dialog.lines, dialog.buttons, { cancel = close() }) end
end

return S
