-- Helm settings, X9D: keys, editing, save and drop (#76). Run by
-- ../helm.lua with the shared table.
local H = ...
local P = H.P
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
    -- Read the values back in the loading phase: helm.lua drops this
    -- part and the screens first, then runs `pending`.
    H.screen = "load"
    H.status = "Reading values"
    H.pending = function()
      H.loader().load_values(function()
        H.screen = "menu"
        H.progress = nil
        H.show_toast("Changes dropped")
      end)
    end
  end, function(s) H.show_toast("Drop: " .. P.status_text(s)) end)
end

function U.menu_rows()
  local rows = {}
  for i = 1, #H.groups do rows[i] = H.groups[i].name end
  rows[#rows + 1] = "Save changes"
  rows[#rows + 1] = "Drop changes"
  rows[#rows + 1] = "Read settings again"
  return rows
end

local function menu_enter()
  local n = #H.groups
  local sel = H.sel
  if sel <= n then
    H.menuSel = sel
    H.log("open " .. H.groups[sel].name)
    local ok = H.C.open_group(H.groups[sel])
    H.log("opened " .. tostring(ok))
    if ok then
      H.group = H.groups[sel]
      H.screen = "group"
      H.sel, H.top = 1, 1
    else
      H.screen = "error"
      H.status = "Settings list unreadable"
    end
  elseif sel == n + 1 then
    open_dialog({ "Save all changes?", "Outputs may pause 1-2 s." }, {
      { "Save", function() do_save() end }, { "Cancel" } })
  elseif sel == n + 2 then
    open_dialog({ "Drop all unsaved changes?", "The saved values come back." }, {
      { "Drop", do_revert }, { "Cancel" } })
  else
    H.menuSel = sel
    H.noCache = true
    H.screen = "wait" -- helm.lua starts over, in the loading phase
  end
end

local function menu_exit()
  if not H.unsaved then
    H.leave = true
    return
  end
  open_dialog({ "There are unsaved changes.", "They're lost at a reboot." }, {
    { "Save and leave", function() do_save(function() H.leave = true end) end },
    { "Leave unsaved", function() H.leave = true end },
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
  local mask = m[6] == 1 and H.info.i2c or H.info.uart
  local out = {}
  for i = 0, 15 do
    if band(mask, bit32.lshift(1, i)) ~= 0 then out[#out + 1] = i end
  end
  out[#out + 1] = 0xFF
  return out
end

local function start_edit(id)
  local m = H.meta[id]
  if band(m[5], F_NO_RADIO) ~= 0 then
    H.show_toast("Set from the CLI only")
    return
  end
  local v = H.vals[id]
  local e = { id = id, m = m, old = v, reps = 0 }
  if m[3] == K_BOOL then
    e.list = { 0, 1 }
  elseif m[3] == K_ENUM then
    e.list = choice_values(m[8])
  elseif m[3] == K_PORT then
    e.list = port_values(m)
  end
  if e.list then
    e.idx = 1
    for i = 1, #e.list do
      if e.list[i] == v then e.idx = i end
    end
    e.v = e.list[e.idx]
  else
    e.v = H.D.signed(m, v)
  end
  H.edit = e
end

-- One step; a held key (rept) goes 1, then 10, then 100 at a time.
local function step_edit(dir, rept)
  local e = H.edit
  e.reps = rept and e.reps + 1 or 0
  if e.list then
    e.idx = math.max(1, math.min(#e.list, e.idx + dir))
    e.v = e.list[e.idx]
    return
  end
  local step = e.reps > 30 and 100 or (e.reps > 10 and 10 or 1)
  local lo, hi = H.D.signed(e.m, e.m[6]), H.D.signed(e.m, e.m[7])
  e.v = math.max(lo, math.min(hi, e.v + dir * step))
end

local function send_edit()
  local e = H.edit
  H.edit = nil
  -- e.v stays signed: bit32 sends a negative as its two's complement.
  -- Never `% 2^32`: the X9D's integers are 32 bits, so that's a float.
  if e.v == H.D.signed(e.m, e.old) then return end
  P.request(P.SET, P.cat(P.u16(e.id), P.u32(e.v)), function()
    H.vals[e.id] = e.v
    H.unsaved = true
    if band(e.m[5], F_REBOOT) ~= 0 then
      H.show_toast("Set: save, then reboot")
    else
      H.show_toast("Set, not saved yet")
    end
  end, function(s) H.show_toast(P.status_text(s)) end)
end

local function move(n, dir)
  H.sel = math.max(1, math.min(n, H.sel + dir))
end

function U.keys(event)
  if event == 0 or P.busy() then return end
  local prev = event == EVT_VIRTUAL_PREV or event == EVT_VIRTUAL_PREV_REPT
  local nextk = event == EVT_VIRTUAL_NEXT or event == EVT_VIRTUAL_NEXT_REPT
  local enter, exit = event == EVT_VIRTUAL_ENTER, event == EVT_VIRTUAL_EXIT
  local screen = H.screen
  if screen == "menu" then
    if prev then move(#U.menu_rows(), -1)
    elseif nextk then move(#U.menu_rows(), 1)
    elseif enter then menu_enter()
    elseif exit then menu_exit() end
  elseif screen == "group" then
    if H.edit then
      if event == EVT_VIRTUAL_INC or event == EVT_VIRTUAL_INC_REPT then
        step_edit(1, event == EVT_VIRTUAL_INC_REPT)
      elseif event == EVT_VIRTUAL_DEC or event == EVT_VIRTUAL_DEC_REPT then
        step_edit(-1, event == EVT_VIRTUAL_DEC_REPT)
      elseif enter then send_edit()
      elseif exit then H.edit = nil end
    elseif prev then move(#H.group.ids, -1)
    elseif nextk then move(#H.group.ids, 1)
    elseif enter then start_edit(H.group.ids[H.sel])
    elseif exit then
      H.screen = "menu"
      H.sel, H.top = H.menuSel, 1
    end
  elseif screen == "dialog" then
    local d = H.dialog
    if prev then d.sel = math.max(1, d.sel - 1)
    elseif nextk then d.sel = math.min(#d.options, d.sel + 1)
    elseif enter or exit then
      H.screen = d.back
      H.dialog = nil
      local fn = enter and d.options[d.sel][2]
      if fn then fn() end
    end
  end
end

return U
