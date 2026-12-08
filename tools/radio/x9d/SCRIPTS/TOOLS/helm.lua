-- Helm settings from the radio (#76), Taranis X9D (212x64, mono).
--
-- EdgeTX tool script: copy SCRIPTS/TOOLS/helm.lua to the same folder on
-- the radio's SD card, then SYS > Tools > "Helm". Talks S.Port, or CRSF
-- when the radio has a CRSF module. Spec of the protocol:
-- .docs/architecture/radio-config.md.
--
-- Every setting comes from Helm itself (ParamMeta), so a new setting in
-- the firmware shows up here with no change to this script. Settings are
-- grouped by their name's first part: out0.min and out0.fs under "out0".
-- Reading all of them takes about a minute over S.Port, so the list is
-- kept on the SD card (helm_<board>.dat next to this script) and read
-- again only when the firmware version changes.
--
-- Keys: +/- move or change, ENTER edits or sends, EXIT cancels or backs
-- out. A change is set at once on the board, but kept over a reboot only
-- after "Save changes". Don't change settings while driving.
local toolName = "TNS|Helm|TNE"

local VERSION = 1
local INFO, META, GET, SET, SAVE, REVERT = 0x01, 0x02, 0x03, 0x04, 0x05, 0x06
local GET_MAX = 62
local TIMEOUT = 200 -- 10 ms ticks, from the last chunk heard
local RETRIES = 5

-- lib/params' numbers.
local F_REBOOT, F_HIDDEN, F_NO_RADIO = 1, 2, 4
local K_BOOL, K_ENUM, K_PORT = 1, 2, 3
local U_CDEG = 3
local UNITS = { [0] = "", " us", " mdps", "", " ms", " Hz", " mg", " dps" }

-- One setting's metadata, by index (cheaper than names on a small radio).
local M_NAME, M_TYPE, M_KIND, M_UNIT, M_FLAGS, M_MIN, M_MAX, M_CHOICES = 1, 2, 3, 4, 5, 6, 7, 8

local band, rshift = bit32.band, bit32.rshift

local link            -- "crsf" or "sport"
local info            -- Info's reply
local meta = {}       -- [id] = { name, type, kind, unit, flags, min, max, choices }
local vals = {}       -- [id] = raw u32
local groups          -- { { name, rows = { { id, label } } } }
local unsaved = false

local screen = "wait" -- wait, load, menu, group, dialog, error
local status = ""     -- the load or error screen's text
local progress        -- { done, total } while loading
local sel, top = 1, 1 -- cursor and first row shown
local menuSel = 1
local group           -- the group shown
local edit            -- the setting being edited
local dialog          -- { text, options = { { label, fn } }, sel, back }
local toast, toastAt
local noCache = false -- "Read settings again": skip the SD card once

---------------------------------------------------------------- bytes

local function u16(v) return { band(v, 0xFF), band(rshift(v, 8), 0xFF) } end
local function u32(v)
  return { band(v, 0xFF), band(rshift(v, 8), 0xFF), band(rshift(v, 16), 0xFF), band(rshift(v, 24), 0xFF) }
end

local function cat(a, b)
  local out = {}
  for i = 1, #a do out[#out + 1] = a[i] end
  for i = 1, #b do out[#out + 1] = b[i] end
  return out
end

local Reader = {}
Reader.__index = Reader
local function reader(msg) return setmetatable({ m = msg, p = 6 }, Reader) end -- after header + status
function Reader:u8() local v = self.m[self.p] or 0; self.p = self.p + 1; return v end
function Reader:u16() return self:u8() + self:u8() * 256 end
function Reader:u32() return self:u16() + self:u16() * 65536 end
function Reader:str()
  local n, s = self:u8(), ""
  for _ = 1, n do s = s .. string.char(self:u8()) end
  return s
end

---------------------------------------------------------------- links

-- Cuts a message into chunks: chunk byte (bit 7 first, bits 3-0
-- sequence), then up to size-1 bytes.
local function chunks(msg, size)
  local out, seq, pos = {}, 0, 1
  repeat
    local c = { (pos == 1 and 0x80 or 0) + seq }
    for i = pos, math.min(pos + size - 2, #msg) do c[#c + 1] = msg[i] end
    out[#out + 1] = c
    pos = pos + size - 1
    seq = (seq + 1) % 16
  until pos > #msg
  return out
end

local function push_chunk(c)
  if link == "crsf" then
    return crossfireTelemetryPush(0x7A, cat({ 0xC8, 0xEA }, c))
  end
  for i = #c + 1, 6 do c[i] = 0 end
  return sportTelemetryPush(0x0D, 0x60, c[1] + c[2] * 256, c[3] + c[4] * 256 + c[5] * 65536 + c[6] * 16777216)
end

-- The next chunk received, or nil.
local function pop_chunk()
  if link == "crsf" then
    local cmd, data = crossfireTelemetryPop()
    while cmd ~= nil do
      if cmd == 0x7B and data[1] == 0xEA and data[2] == 0xC8 then
        local c = {}
        for i = 3, #data do c[#c + 1] = data[i] end
        return c
      end
      cmd, data = crossfireTelemetryPop()
    end
    return nil
  end
  local phys, prim, app, value = sportTelemetryPop()
  while phys ~= nil do
    if prim == 0x32 then
      return cat(u16(app), u32(value))
    end
    phys, prim, app, value = sportTelemetryPop()
  end
  return nil
end

---------------------------------------------------------------- requests

local reqId = 0
local cur -- the request in flight
local rx  -- the reply being put together

-- One request at a time. onOk(reader) on status ok, onErr(status) on
-- any other status, onErr(nil) when no reply came after the retries.
local function request(typ, body, onOk, onErr)
  reqId = (reqId + 1) % 256
  cur = {
    typ = typ, ok = onOk, err = onErr, next = 1, heard = getTime(), tries = 1,
    chunks = chunks(cat({ VERSION, typ, reqId, #body }, body), link == "crsf" and 58 or 6),
  }
  rx = nil
end

-- A whole reply, or nil while incomplete.
local function take_reply(c)
  if band(c[1], 0x80) ~= 0 then
    rx = { msg = {}, seq = band(c[1], 0x0F) }
  elseif rx == nil or band(c[1], 0x0F) ~= (rx.seq + 1) % 16 then
    rx = nil -- a gap: wait for the retry
    return nil
  else
    rx.seq = band(c[1], 0x0F)
  end
  for i = 2, #c do rx.msg[#rx.msg + 1] = c[i] end
  local m = rx.msg
  if #m >= 4 and #m >= 4 + m[4] then
    return m
  end
  return nil
end

local function poll()
  if cur == nil then return end
  if cur.next <= #cur.chunks then
    if push_chunk(cur.chunks[cur.next]) then
      cur.next = cur.next + 1
      cur.heard = getTime()
    end
    return
  end
  local c = pop_chunk()
  while c ~= nil do
    cur.heard = getTime()
    local m = take_reply(c)
    if m ~= nil then
      if m[2] == cur.typ + 0x80 and m[3] == reqId then
        local done = cur
        cur = nil
        if m[5] == 0 then done.ok(reader(m)) else done.err(m[5]) end
        return
      end
      rx = nil -- a late reply to an older request
    end
    c = pop_chunk()
  end
  if getTime() - cur.heard > TIMEOUT then
    if cur.tries < RETRIES then
      cur.tries = cur.tries + 1
      cur.next = 1
      cur.heard = getTime()
      rx = nil
    else
      local done = cur
      cur = nil
      done.err(nil)
    end
  end
end

local function status_text(s)
  if s == nil then return "no reply" end
  local names = { [0] = "ok", "out of range", "min/center/max order", "must be 0 or 1", "not a choice",
    "format", "no such port", "port in use", "unknown setting", "flash write failed", "busy, try again" }
  local proto = { [0x80] = "unknown request", [0x81] = "bad length", [0x82] = "not from the radio",
    [0x83] = "protocol version", [0x84] = "reply too big" }
  return names[s] or proto[s] or string.format("error 0x%02X", s)
end

local function show_toast(text)
  toast = text
  toastAt = getTime()
end

---------------------------------------------------------------- values

local function signed(m, v)
  if m[M_TYPE] == 1 and v >= 2147483648 then return v - 4294967296 end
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

local function choice_values(ch)
  local out, pos = {}, 1
  while true do
    local s, e, num = string.find(ch, "(%d+)=", pos)
    if s == nil then return out end
    out[#out + 1] = tonumber(num)
    pos = e + 1
  end
end

local function port_values(m)
  local mask = m[M_MIN] == 1 and info.i2c or info.uart
  local out = {}
  for i = 0, 15 do
    if band(mask, bit32.lshift(1, i)) ~= 0 then out[#out + 1] = i end
  end
  out[#out + 1] = 0xFF
  return out
end

local function number(m, v)
  v = signed(m, v)
  if m[M_UNIT] == U_CDEG then return string.format("%.2f deg", v / 100) end
  return string.format("%d", v) .. (UNITS[m[M_UNIT]] or "")
end

local function fmt_value(m, v)
  if v == nil then return "---" end
  local kind = m[M_KIND]
  if kind == K_BOOL then return v ~= 0 and "on" or "off" end
  if kind == K_ENUM then return choice_label(m[M_CHOICES], v) or string.format("%d", v) end
  if kind == K_PORT then return v == 0xFF and "none" or string.char(65 + v) end
  return number(m, v)
end

---------------------------------------------------------------- loading

local function cache_path()
  return "/SCRIPTS/TOOLS/helm_" .. string.gsub(info.board, "[^%w_%-]", "_") .. ".dat"
end

local function cache_key()
  return "v1|" .. info.fw .. "|" .. info.count
end

local function split(line)
  local out, pos = {}, 1
  while true do
    local e = string.find(line, "|", pos, true)
    if e == nil then
      out[#out + 1] = string.sub(line, pos)
      return out
    end
    out[#out + 1] = string.sub(line, pos, e - 1)
    pos = e + 1
  end
end

-- The settings list from the SD card, if it matches this firmware.
local function load_cache()
  local f = io.open(cache_path(), "r")
  if f == nil then return false end
  local data, s = "", io.read(f, 512)
  while s ~= nil and #s > 0 do
    data = data .. s
    s = io.read(f, 512)
  end
  io.close(f)
  local pos, id, list = 1, -1, {}
  while true do
    local e = string.find(data, "\n", pos, true)
    if e == nil then break end
    local line = string.sub(data, pos, e - 1)
    pos = e + 1
    if id < 0 then
      if line ~= cache_key() then return false end
    else
      local p = split(line)
      if #p ~= 8 then return false end
      list[id] = { p[1], tonumber(p[2]), tonumber(p[3]), tonumber(p[4]), tonumber(p[5]),
        tonumber(p[6]), tonumber(p[7]), p[8] }
    end
    id = id + 1
  end
  if id ~= info.count then return false end
  meta = list
  return true
end

local function save_cache()
  local f = io.open(cache_path(), "w")
  if f == nil then return end
  io.write(f, cache_key(), "\n")
  for id = 0, info.count - 1 do
    local m = meta[id]
    io.write(f, m[1], "|", m[2], "|", m[3], "|", m[4], "|", m[5], "|", m[6], "|", m[7], "|", m[8], "\n")
  end
  io.close(f)
end

local function build_groups()
  groups = {}
  local byName = {}
  for id = 0, info.count - 1 do
    local m = meta[id]
    if band(m[M_FLAGS], F_HIDDEN) == 0 then
      local dot = string.find(m[M_NAME], ".", 1, true)
      local g = dot and string.sub(m[M_NAME], 1, dot - 1) or "general"
      local grp = byName[g]
      if grp == nil then
        grp = { name = g, rows = {} }
        byName[g] = grp
        groups[#groups + 1] = grp
      end
      grp.rows[#grp.rows + 1] = { id = id, label = dot and string.sub(m[M_NAME], dot + 1) or m[M_NAME] }
    end
  end
end

local start

local function fail(text)
  screen = "error"
  status = text
end

-- Every value, then done(). A lost chunk costs the whole reply, so S.Port
-- (6-byte chunks) reads 16 values at a time, about 14 chunks, not 62.
local function load_values(done)
  local first = 0
  local block = link == "crsf" and GET_MAX or 16
  local function next_block()
    local n = math.min(block, info.count - first)
    request(GET, cat(u16(first), { n }), function(r)
      r:u16()
      local got = r:u8()
      for i = 0, got - 1 do vals[first + i] = r:u32() end
      first = first + got
      progress = { first, info.count }
      if first < info.count then next_block() else done() end
    end, function(s) fail("Reading values: " .. status_text(s)) end)
  end
  status = "Reading values"
  progress = { 0, info.count }
  next_block()
end

local function show_menu()
  progress = nil
  screen = "menu"
  sel, top = menuSel, 1
end

local function load_meta(id)
  if id >= info.count then
    save_cache()
    build_groups()
    load_values(show_menu)
    return
  end
  progress = { id, info.count }
  request(META, u16(id), function(r)
    r:u16()
    local typ, kind, unit, flags = r:u8(), r:u8(), r:u8(), r:u8()
    local min, max = r:u32(), r:u32()
    r:u32() -- default
    local name = r:str()
    meta[id] = { name, typ, kind, unit, flags, min, max, r:str() }
    load_meta(id + 1)
  end, function(s) fail("Reading settings: " .. status_text(s)) end)
end

local function has_telemetry()
  return getRSSI() > 0
end

start = function()
  screen = "load"
  status = "Asking Helm"
  progress = nil
  request(INFO, {}, function(r)
    local ver = r:u8()
    r:u8() -- capabilities: none used yet
    local flags = r:u8()
    info = { count = r:u16() }
    r:u8() -- max message length
    info.uart, info.i2c = r:u16(), r:u16()
    info.board, info.fw = r:str(), r:str()
    if ver ~= VERSION then
      fail("Helm speaks v" .. ver .. ", this script v" .. VERSION)
      return
    end
    unsaved = band(flags, 1) ~= 0
    if not noCache and load_cache() then
      build_groups()
      load_values(show_menu)
    else
      noCache = false
      status = "Reading settings (once)"
      meta = {}
      load_meta(0)
    end
  end, function(s) fail("Helm: " .. status_text(s)) end)
end

---------------------------------------------------------------- actions

local function open_dialog(text, options)
  dialog = { text = text, options = options, sel = 1, back = screen }
  screen = "dialog"
end

local function close_dialog()
  screen = dialog.back
  dialog = nil
end

local function busy()
  return cur ~= nil
end

local function do_save(after)
  request(SAVE, {}, function()
    unsaved = false
    show_toast("Saved")
    if after then after() end
  end, function(s) show_toast("Save: " .. status_text(s)) end)
end

local function do_revert()
  request(REVERT, {}, function()
    unsaved = false
    load_values(function()
      screen = "menu"
      progress = nil
      show_toast("Changes dropped")
    end)
    screen = "load"
  end, function(s) show_toast("Revert: " .. status_text(s)) end)
end

local leave = false

local function menu_rows()
  local rows = {}
  for i = 1, #groups do rows[i] = groups[i].name end
  rows[#rows + 1] = "Save changes"
  rows[#rows + 1] = "Drop changes"
  rows[#rows + 1] = "Read settings again"
  return rows
end

local function menu_enter()
  local n = #groups
  if sel <= n then
    menuSel = sel
    group = groups[sel]
    screen = "group"
    sel, top = 1, 1
  elseif sel == n + 1 then
    open_dialog({ "Save all changes?", "Outputs may pause 1-2 s." }, {
      { "Save", function() do_save() end }, { "Cancel" } })
  elseif sel == n + 2 then
    open_dialog({ "Drop all unsaved changes?", "The saved values come back." }, {
      { "Drop", do_revert }, { "Cancel" } })
  else
    menuSel = sel
    noCache = true
    start()
  end
end

local function menu_exit()
  if not unsaved then
    leave = true
    return
  end
  open_dialog({ "There are unsaved changes.", "They're lost at a reboot." }, {
    { "Save and leave", function() do_save(function() leave = true end) end },
    { "Leave unsaved", function() leave = true end },
    { "Stay" } })
end

local function start_edit(row)
  local m = meta[row.id]
  if band(m[M_FLAGS], F_NO_RADIO) ~= 0 then
    show_toast("Set from the CLI only")
    return
  end
  local v = vals[row.id]
  edit = { id = row.id, m = m, old = v, reps = 0 }
  local kind = m[M_KIND]
  if kind == K_BOOL then
    edit.list = { 0, 1 }
  elseif kind == K_ENUM then
    edit.list = choice_values(m[M_CHOICES])
  elseif kind == K_PORT then
    edit.list = port_values(m)
  end
  if edit.list then
    edit.idx = 1
    for i = 1, #edit.list do
      if edit.list[i] == v then edit.idx = i end
    end
    edit.v = edit.list[edit.idx]
  else
    edit.v = signed(m, v)
  end
end

local function step_edit(dir, rept)
  edit.reps = rept and edit.reps + 1 or 0
  if edit.list then
    edit.idx = math.max(1, math.min(#edit.list, edit.idx + dir))
    edit.v = edit.list[edit.idx]
    return
  end
  local step = edit.reps > 30 and 100 or (edit.reps > 10 and 10 or 1)
  local m = edit.m
  local lo, hi = signed(m, m[M_MIN]), signed(m, m[M_MAX])
  edit.v = math.max(lo, math.min(hi, edit.v + dir * step))
end

local function send_edit()
  local e = edit
  edit = nil
  local raw = e.v % 4294967296
  if raw == e.old then return end
  request(SET, cat(u16(e.id), u32(raw)), function()
    vals[e.id] = raw
    unsaved = true
    if band(e.m[M_FLAGS], F_REBOOT) ~= 0 then
      show_toast("Set: save, then reboot")
    else
      show_toast("Set, not saved yet")
    end
  end, function(s) show_toast(status_text(s)) end)
end

---------------------------------------------------------------- keys

local function move(n, dir)
  sel = math.max(1, math.min(n, sel + dir))
end

local function is(event, a, b) return event == a or (b ~= nil and event == b) end

local function keys(event)
  if event == 0 or busy() then return end
  local prev = is(event, EVT_VIRTUAL_PREV, EVT_VIRTUAL_PREV_REPT)
  local nextk = is(event, EVT_VIRTUAL_NEXT, EVT_VIRTUAL_NEXT_REPT)
  if screen == "wait" or screen == "error" then
    if event == EVT_VIRTUAL_EXIT then leave = true
    elseif event == EVT_VIRTUAL_ENTER then screen = "wait" end
  elseif screen == "menu" then
    if prev then move(#menu_rows(), -1)
    elseif nextk then move(#menu_rows(), 1)
    elseif event == EVT_VIRTUAL_ENTER then menu_enter()
    elseif event == EVT_VIRTUAL_EXIT then menu_exit() end
  elseif screen == "group" then
    if edit then
      if is(event, EVT_VIRTUAL_INC, EVT_VIRTUAL_INC_REPT) then step_edit(1, event == EVT_VIRTUAL_INC_REPT)
      elseif is(event, EVT_VIRTUAL_DEC, EVT_VIRTUAL_DEC_REPT) then step_edit(-1, event == EVT_VIRTUAL_DEC_REPT)
      elseif event == EVT_VIRTUAL_ENTER then send_edit()
      elseif event == EVT_VIRTUAL_EXIT then edit = nil end
    elseif prev then move(#group.rows, -1)
    elseif nextk then move(#group.rows, 1)
    elseif event == EVT_VIRTUAL_ENTER then start_edit(group.rows[sel])
    elseif event == EVT_VIRTUAL_EXIT then
      screen = "menu"
      sel, top = menuSel, 1
    end
  elseif screen == "dialog" then
    if prev then dialog.sel = math.max(1, dialog.sel - 1)
    elseif nextk then dialog.sel = math.min(#dialog.options, dialog.sel + 1)
    elseif event == EVT_VIRTUAL_ENTER then
      local fn = dialog.options[dialog.sel][2]
      close_dialog()
      if fn then fn() end
    elseif event == EVT_VIRTUAL_EXIT then close_dialog() end
  end
end

---------------------------------------------------------------- drawing

local ROWS = 6
local W

local function title(text, right)
  lcd.drawFilledRectangle(0, 0, W, 8)
  lcd.drawText(1, 0, text, INVERS)
  if right then lcd.drawText(W - 1, 1, right, SMLSIZE + INVERS + RIGHT) end
end

local function footer(text)
  if toast and getTime() - toastAt < 300 then text = toast end
  if busy() then text = "Sending..." end
  if text then lcd.drawText(1, 57, text, SMLSIZE) end
end

local function scroll(n)
  if sel < top then top = sel end
  if sel > top + ROWS - 1 then top = sel - ROWS + 1 end
  if top > math.max(1, n - ROWS + 1) then top = math.max(1, n - ROWS + 1) end
end

local function draw_bar(y, done, total)
  lcd.drawRectangle(1, y, W - 2, 7)
  if total > 0 then lcd.drawFilledRectangle(1, y, math.floor((W - 2) * done / total), 7) end
end

local function head()
  return "Helm " .. (info and info.board or "") .. (unsaved and " *" or "")
end

local function hint(m)
  local parts = ""
  if band(m[M_FLAGS], F_NO_RADIO) ~= 0 then
    parts = "CLI only"
  elseif m[M_KIND] == 0 then
    parts = number(m, m[M_MIN]) .. " to " .. number(m, m[M_MAX])
  end
  if band(m[M_FLAGS], F_REBOOT) ~= 0 then
    parts = parts .. (parts ~= "" and ", " or "") .. "reboot to apply"
  end
  return parts
end

local function draw()
  lcd.clear()
  local linkName = link == "crsf" and "CRSF" or "S.Port"
  if screen == "wait" then
    title("Helm", linkName)
    lcd.drawText(1, 20, "No telemetry from the receiver.")
    lcd.drawText(1, 30, "Is the boat on and bound?")
    footer("EXIT: leave")
  elseif screen == "load" then
    title(head(), linkName)
    lcd.drawText(1, 20, status)
    if progress then
      draw_bar(32, progress[1], progress[2])
      lcd.drawText(1, 42, progress[1] .. " / " .. progress[2], SMLSIZE)
    end
    footer(cur and cur.tries > 1 and ("retry " .. cur.tries) or nil)
  elseif screen == "error" then
    title(head(), linkName)
    lcd.drawText(1, 20, status)
    footer("ENTER: try again  EXIT: leave")
  elseif screen == "menu" then
    local rows = menu_rows()
    scroll(#rows)
    title(head(), linkName)
    for i = top, math.min(#rows, top + ROWS - 1) do
      lcd.drawText(1, 9 + (i - top) * 8, rows[i], i == sel and INVERS or 0)
    end
    footer(unsaved and "* unsaved changes" or nil)
  elseif screen == "group" then
    scroll(#group.rows)
    title(group.name .. (unsaved and " *" or ""), linkName)
    for i = top, math.min(#group.rows, top + ROWS - 1) do
      local row = group.rows[i]
      local m = meta[row.id]
      local y = 9 + (i - top) * 8
      local editing = edit and i == sel
      lcd.drawText(1, y, row.label, (i == sel and not editing) and INVERS or 0)
      local v = editing and (edit.v % 4294967296) or vals[row.id]
      lcd.drawText(W - 1, y, fmt_value(m, v), RIGHT + (editing and (INVERS + BLINK) or 0))
    end
    footer(hint(meta[group.rows[sel].id]))
  elseif screen == "dialog" then
    title(head(), linkName)
    for i = 1, #dialog.text do lcd.drawText(1, 2 + i * 9, dialog.text[i]) end
    for i = 1, #dialog.options do
      lcd.drawText(8, 24 + i * 8, dialog.options[i][1], i == dialog.sel and INVERS or 0)
    end
    footer()
  end
end

---------------------------------------------------------------- main

local function init()
  W = LCD_W or 212
  if crossfireTelemetryPush ~= nil and crossfireTelemetryPush() then
    link = "crsf"
  else
    link = "sport"
  end
end

local function run(event)
  keys(event)
  if leave then return 1 end
  if screen == "wait" and has_telemetry() then start() end
  poll()
  draw()
  return 0
end

return { init = init, run = run }
