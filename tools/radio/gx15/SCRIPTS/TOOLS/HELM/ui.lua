-- Helm settings, GX15: keys and taps, editing, save and drop (#76). Run
-- by ../helm.lua with the shared table.
--
-- Keys and touch end in the same functions: a tap on a row is the
-- roller moving there and ENTER; "<" in the title is EXIT.
local H = ...
local P, A, D = H.P, H.A, H.D
local band = bit32.band

local U = {}

-- lib/params' numbers.
local F_REBOOT, F_NO_RADIO = 1, 4
local K_BOOL, K_ENUM, K_PORT = 1, 2, 3

local function open_dialog(text, options)
  H.dialog = { text = text, options = options, sel = 1, back = H.screen }
  H.screen = "dialog"
end

local function do_save(after)
  P.request(P.SAVE, {}, function()
    H.unsaved = false
    H.show_toast("Saved")
    if after then after() end
  end, function(s) H.show_toast("Save: " .. P.status_text(s)) end)
end

local function do_revert()
  P.request(P.REVERT, {}, function()
    H.unsaved = false
    A.load_values(function()
      H.screen = "menu"
      H.progress = nil
      H.show_toast("Changes dropped")
    end)
  end, function(s) H.show_toast("Drop: " .. P.status_text(s)) end)
end

-- { label, value } per menu row.
function U.menu_rows()
  local rows = {}
  for i = 1, #H.groups do rows[i] = { H.groups[i].name, #H.groups[i].ids .. "  >" } end
  rows[#rows + 1] = { "Save changes" }
  rows[#rows + 1] = { "Drop changes" }
  rows[#rows + 1] = { "Read settings again" }
  return rows
end

local function menu_enter()
  local n = #H.groups
  local sel = H.sel
  if sel <= n then
    H.menuSel = sel
    H.group = H.groups[sel]
    H.screen = "group"
    H.sel, H.top = 1, 1
  elseif sel == n + 1 then
    open_dialog({ "Save all changes?", "Outputs may pause for 1-2 s." }, {
      { "Save", function() do_save() end }, { "Cancel" } })
  elseif sel == n + 2 then
    open_dialog({ "Drop all unsaved changes?", "The saved values come back." }, {
      { "Drop", do_revert }, { "Cancel" } })
  else
    H.menuSel = sel
    H.noCache = true
    H.screen = "wait" -- helm.lua starts over
  end
end

local function menu_exit()
  if not H.unsaved then
    H.leave = true
    return
  end
  open_dialog({ "There are unsaved changes.", "They're lost at a reboot." }, {
    { "Save, leave", function() do_save(function() H.leave = true end) end },
    { "Leave", function() H.leave = true end },
    { "Stay" } })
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

local function start_edit(id)
  local m = H.meta[id]
  if band(m.flags, F_NO_RADIO) ~= 0 then
    H.show_toast("Set from the CLI only")
    return
  end
  local v = H.vals[id]
  local e = { id = id, m = m, old = v, reps = 0 }
  if m.kind == K_BOOL then
    e.list = { 0, 1 }
  elseif m.kind == K_ENUM then
    e.list = choice_values(m.choices)
  elseif m.kind == K_PORT then
    e.list = port_values(m)
  end
  if e.list then
    e.idx, e.top = 1, 1
    for i = 1, #e.list do
      if e.list[i] == v then e.idx = i end
    end
  else
    e.v = D.signed(m, v)
  end
  H.edit = e
end

-- A number by `step`; a list choice by one.
function U.step_edit(step)
  local e = H.edit
  if e == nil then return end
  if e.list then
    e.idx = math.max(1, math.min(#e.list, e.idx + (step > 0 and 1 or -1)))
    return
  end
  local lo, hi = D.signed(e.m, e.m.min), D.signed(e.m, e.m.max)
  e.v = math.max(lo, math.min(hi, e.v + step))
end

-- One roller or key step; a held key (rept) goes 1, then 10, then 100.
local function key_step(dir, rept)
  local e = H.edit
  e.reps = rept and e.reps + 1 or 0
  U.step_edit(dir * (e.reps > 30 and 100 or (e.reps > 10 and 10 or 1)))
end

function U.cancel_edit()
  H.edit = nil
end

function U.send_edit()
  local e = H.edit
  H.edit = nil
  if e == nil then return end
  local v = e.list and e.list[e.idx] or e.v
  -- v stays signed: bit32 sends a negative as its two's complement.
  -- Never `% 2^32`: with 32-bit integers that's a float.
  if v == D.signed(e.m, e.old) then return end
  P.request(P.SET, P.cat(P.u16(e.id), P.u32(v)), function()
    H.vals[e.id] = v
    H.unsaved = true
    if band(e.m.flags, F_REBOOT) ~= 0 then
      H.show_toast("Set: save, then reboot to apply")
    else
      H.show_toast("Set, not saved yet")
    end
  end, function(s) H.show_toast(P.status_text(s)) end)
end

-- A choice tapped in the list: set it.
function U.pick(i)
  H.edit.idx = i
  U.send_edit()
end

-- A dialog button.
function U.choose(i)
  local d = H.dialog
  H.screen = d.back
  H.dialog = nil
  local fn = i and d.options[i][2]
  if fn then fn() end
end

function U.retry()
  H.screen = "wait"
end

-- A tap on list row i: move there and open or edit it.
function U.tap_row(i)
  if H.screen == "menu" then
    H.sel = i
    menu_enter()
  elseif H.screen == "group" then
    local was = H.edit and H.edit.id
    H.edit = nil
    H.sel = i
    if was ~= H.group.ids[i] then start_edit(H.group.ids[i]) end
  end
end

-- EXIT, or "<" in the title.
function U.back()
  local screen = H.screen
  if screen == "menu" then
    menu_exit()
  elseif screen == "group" then
    if H.edit then
      H.edit = nil
    else
      H.screen = "menu"
      H.sel, H.top = H.menuSel, 1
    end
  elseif screen == "dialog" then
    U.choose(nil)
  elseif screen ~= "load" then
    H.leave = true
  end
end

local function move(n, dir)
  H.sel = math.max(1, math.min(n, H.sel + dir))
end

local function list_len()
  if H.screen == "menu" then return #U.menu_rows() end
  if H.screen == "group" then return #H.group.ids end
  return 0
end

-- Dragging scrolls the list, or the choice list when it's open; the
-- selection stays on screen.
local slid = 0
local function slide(dy)
  slid = slid + dy
  local e = H.edit
  while math.abs(slid) >= D.ROW_H do
    local dir = slid > 0 and -1 or 1
    slid = slid + dir * D.ROW_H
    if e and e.list then
      e.top = math.max(1, math.min(e.top + dir, #e.list - D.POP_ROWS + 1))
      e.idx = math.max(e.top, math.min(e.idx, e.top + D.POP_ROWS - 1))
    else
      local n = list_len()
      H.top = math.max(1, math.min(H.top + dir, n - D.ROWS + 1))
      H.sel = math.max(H.top, math.min(H.sel, H.top + D.ROWS - 1, n))
    end
  end
end

local function tap(x, y)
  local hits = H.hits
  for i = #hits, 1, -1 do -- the last drawn is on top
    local h = hits[i]
    if x >= h[1] and x < h[1] + h[3] and y >= h[2] and y < h[2] + h[4] then
      h[5]()
      return
    end
  end
end

local function is(event, name)
  return name ~= nil and event == name
end

function U.input(event, touch)
  if event == 0 then return end
  if P.busy() then return end
  if touch ~= nil then
    if is(event, EVT_TOUCH_FIRST) then
      slid = 0
    elseif is(event, EVT_TOUCH_SLIDE) then
      if H.screen == "menu" or H.screen == "group" then slide(touch.slideY or 0) end
    elseif is(event, EVT_TOUCH_TAP) then
      tap(touch.x, touch.y)
    end
    return
  end
  local prev = event == EVT_VIRTUAL_PREV or event == EVT_VIRTUAL_PREV_REPT
  local nextk = event == EVT_VIRTUAL_NEXT or event == EVT_VIRTUAL_NEXT_REPT
  local inc = event == EVT_VIRTUAL_INC or event == EVT_VIRTUAL_INC_REPT
  local dec = event == EVT_VIRTUAL_DEC or event == EVT_VIRTUAL_DEC_REPT
  local enter, exit = event == EVT_VIRTUAL_ENTER, event == EVT_VIRTUAL_EXIT
  local screen = H.screen
  if exit then
    U.back()
  elseif screen == "menu" then
    if prev then move(list_len(), -1)
    elseif nextk then move(list_len(), 1)
    elseif enter then menu_enter() end
  elseif screen == "group" then
    if H.edit then
      if inc then key_step(1, event == EVT_VIRTUAL_INC_REPT)
      elseif dec then key_step(-1, event == EVT_VIRTUAL_DEC_REPT)
      elseif enter then U.send_edit() end
    elseif prev then move(list_len(), -1)
    elseif nextk then move(list_len(), 1)
    elseif enter then start_edit(H.group.ids[H.sel]) end
  elseif screen == "dialog" then
    local d = H.dialog
    if prev then d.sel = math.max(1, d.sel - 1)
    elseif nextk then d.sel = math.min(#d.options, d.sel + 1)
    elseif enter then U.choose(d.sel) end
  elseif screen == "error" then
    if enter then U.retry() end
  end
end

return U
