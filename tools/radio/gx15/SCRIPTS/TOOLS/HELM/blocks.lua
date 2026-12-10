-- heimdall-radio UI blocks for colour EdgeTX radios, v2.
--
-- A product ships its own copy of this file in its own script folder
-- (see README.md) and loads it with loadScript:
--
--   local B = loadScript("/SCRIPTS/TOOLS/HELM/blocks.lua")()
--   local ui = B.new()                 -- the whole screen; a widget: B.new(zone)
--
-- Four parts:
--   tokens       colours by role, from the radio's theme, and sizes
--   controllers  state and input, no drawing: B.list, B.number, B.choice
--   layout       rectangles: B.layout.rows, cols, grid, inset, center
--   views        draw into a rectangle and take input: ui:list, ui:button,
--                ui:tile, ui:bar, ... The same view works on a full page
--                and in a small widget zone.
--
-- Immediate mode: every run() the script draws the screen from its own
-- state, and the views register what can be tapped and focused:
--
--   ui:frame(event, touch)             -- starts a frame; event 0: draw only
--   local body, foot = ui:page("Helm", { back = leave })
--   ui:list(rows, body, row)           -- rows = B.list(n), kept by the script
--   ui:footer(foot, "hint")
--   ui:done()                          -- the frame's input goes to a view
--
-- Focus works like EdgeTX's: the roller moves through everything that
-- can take focus, in the order it was drawn (a list's rows first, then
-- on to the next view at its ends); ENTER acts on it. A popup (choices,
-- dialog) takes focus while it's open and gives it back after. EXIT
-- closes the popup, else goes to the page's back. Taps go to what was
-- drawn last at that spot; dragging scrolls the list under the finger.
--
-- Colours follow EdgeTX's own use of the theme: content sits on PRIMARY2
-- surfaces (never straight on the SECONDARY3 page), the selection is
-- FOCUS, editing EDIT, "on" ACTIVE. So a script looks like the radio's
-- own menus in any theme.
local B = { VERSION = 2 }

local function clamp(v, lo, hi)
  if v < lo then return lo end
  if v > hi then return hi end
  return v
end
B.clamp = clamp

local function is(e, name) return name ~= nil and e == name end

local function key_dir(e)
  if is(e, EVT_VIRTUAL_NEXT) or is(e, EVT_VIRTUAL_NEXT_REPT) then return 1 end
  if is(e, EVT_VIRTUAL_PREV) or is(e, EVT_VIRTUAL_PREV_REPT) then return -1 end
  return 0
end

local function value_dir(e)
  if is(e, EVT_VIRTUAL_INC) or is(e, EVT_VIRTUAL_INC_REPT) then return 1 end
  if is(e, EVT_VIRTUAL_DEC) or is(e, EVT_VIRTUAL_DEC_REPT) then return -1 end
  return 0
end
B.key_dir, B.value_dir = key_dir, value_dir

local function is_rept(e)
  return is(e, EVT_VIRTUAL_INC_REPT) or is(e, EVT_VIRTUAL_DEC_REPT)
    or is(e, EVT_VIRTUAL_NEXT_REPT) or is(e, EVT_VIRTUAL_PREV_REPT)
end

---------------------------------------------------------------- tokens

local function slot(name) return _G["COLOR_THEME_" .. name] or 0 end

-- Colours by role and sizes for an area w x h: small areas (a widget
-- zone) get smaller rows and the small font.
function B.tokens(w, h)
  local small = h < 200 or w < 300
  return {
    page = slot("SECONDARY3"),     -- behind everything
    surface = slot("PRIMARY2"),    -- rows, cards, buttons, popups
    text = slot("PRIMARY1"),       -- on a surface
    ctrl = slot("SECONDARY1"),     -- a button's text
    border = slot("SECONDARY2"),   -- around and between surfaces
    head = slot("SECONDARY1"),     -- title bar
    onHead = slot("PRIMARY2"),
    sel = slot("FOCUS"),           -- the selection, a focus outline
    onSel = slot("PRIMARY2"),
    edit = slot("EDIT"),           -- being edited
    onEdit = slot("PRIMARY2"),
    on = slot("ACTIVE"),           -- a button that's on
    onOn = slot("PRIMARY1"),
    warn = slot("WARNING"),
    dim = slot("DISABLED"),
    font = small and (SMLSIZE or 0) or 0,
    small = small,
    rowH = small and 24 or 36,
    headH = small and 22 or 32,
    footH = small and 22 or 34,
    pad = small and 6 or 12,
    gap = small and 3 or 6,
  }
end

---------------------------------------------------------------- layout

-- Rectangles are { x, y, w, h }. A spec splits a length: numbers are
-- pixels, "*" (or "2*") shares what's left.
local L = {}
B.layout = L

function L.rect(x, y, w, h) return { x = x, y = y, w = w, h = h } end

-- r made smaller: by a on every side, or a left/right and b top/bottom.
function L.inset(r, a, b)
  b = b or a
  return { x = r.x + a, y = r.y + b, w = math.max(0, r.w - 2 * a), h = math.max(0, r.h - 2 * b) }
end

local function share(s) return tonumber((string.gsub(s, "%*", ""))) or 1 end

local function sizes(total, spec, gap)
  local fixed, shares = gap * (#spec - 1), 0
  for _, s in ipairs(spec) do
    if type(s) == "number" then fixed = fixed + s else shares = shares + share(s) end
  end
  local left = math.max(0, total - fixed)
  local out, used, last = {}, 0, nil
  for i, s in ipairs(spec) do
    if type(s) == "number" then
      out[i] = s
    else
      out[i] = math.floor(left * share(s) / shares)
      used = used + out[i]
      last = i
    end
  end
  if last then out[last] = out[last] + left - used end -- rounding goes to the last share
  return out
end

-- r split top to bottom.
function L.rows(r, spec, gap)
  gap = gap or 0
  local out, y = {}, r.y
  for i, h in ipairs(sizes(r.h, spec, gap)) do
    out[i] = { x = r.x, y = y, w = r.w, h = h }
    y = y + h + gap
  end
  return out
end

-- r split left to right.
function L.cols(r, spec, gap)
  gap = gap or 0
  local out, x = {}, r.x
  for i, w in ipairs(sizes(r.w, spec, gap)) do
    out[i] = { x = x, y = r.y, w = w, h = r.h }
    x = x + w + gap
  end
  return out
end

-- r as nc x nr cells, row by row.
function L.grid(r, nc, nr, gap)
  gap = gap or 0
  local cs, rs = {}, {}
  for i = 1, nc do cs[i] = "*" end
  for i = 1, nr do rs[i] = "*" end
  local out = {}
  for _, row in ipairs(L.rows(r, rs, gap)) do
    for _, cell in ipairs(L.cols(row, cs, gap)) do out[#out + 1] = cell end
  end
  return out
end

-- A w x h rectangle in the middle of r (no bigger than r).
function L.center(r, w, h)
  w, h = math.min(w, r.w), math.min(h, r.h)
  return { x = r.x + math.floor((r.w - w) / 2), y = r.y + math.floor((r.h - h) / 2), w = w, h = h }
end

---------------------------------------------------------------- controllers

-- A list: which of n rows is selected, which is at the top. The view
-- sets how many rows fit.
local List = {}
List.__index = List

function B.list(n)
  return setmetatable({ n = n or 0, sel = 1, top = 1, rows = 1 }, List)
end

function List:fit(rows)
  self.rows = math.max(1, rows or self.rows)
  self.sel = clamp(self.sel, 1, math.max(1, self.n))
  if self.sel < self.top then self.top = self.sel end
  if self.sel > self.top + self.rows - 1 then self.top = self.sel - self.rows + 1 end
  self.top = clamp(self.top, 1, math.max(1, self.n - self.rows + 1))
end

-- Moves the selection by d; false at an end (focus moves on then).
function List:move(d)
  local s = clamp(self.sel + d, 1, math.max(1, self.n))
  if s == self.sel then return false end
  self.sel = s
  self:fit()
  return true
end

function List:select(i)
  self.sel = i
  self:fit()
end

-- Scrolls by d rows (a drag); the selection stays on screen.
function List:scroll(d)
  self.top = clamp(self.top + d, 1, math.max(1, self.n - self.rows + 1))
  self.sel = clamp(self.sel, self.top, math.min(self.n, self.top + self.rows - 1))
end

-- A number being edited: o = { value, min, max, step, fmt(v) }.
local Num = {}
Num.__index = Num

function B.number(o)
  return setmetatable({ value = o.value or 0, min = o.min or -2147483648, max = o.max or 2147483647,
    step = o.step or 1, fmt = o.fmt, reps = 0 }, Num)
end

function Num:add(n)
  self.value = clamp(self.value + n * self.step, self.min, self.max)
end

-- A held roller's step: 1, then 10 after a while, then 100.
function Num:accel(e)
  self.reps = is_rept(e) and self.reps + 1 or 0
  return self.reps > 30 and 100 or (self.reps > 10 and 10 or 1)
end

-- Takes the roller; true if it did.
function Num:key(e)
  local d = value_dir(e)
  if d == 0 then return false end
  self:add(d * self:accel(e))
  return true
end

function Num:text()
  if self.fmt then return self.fmt(self.value) end
  return tostring(self.value)
end

-- A choice from labels; current is marked "now".
function B.choice(labels, current)
  local c = { labels = labels, current = current, list = B.list(#labels) }
  c.list.sel = current or 1
  return c
end

---------------------------------------------------------------- the kit

local UI = {}
UI.__index = UI
B.UI = UI
local draw_toasts -- below, with toast

-- A kit for an area: the whole screen, or a widget's zone.
function B.new(zone)
  local ui = setmetatable({}, UI)
  ui:resize(zone)
  ui.event = 0
  ui.hits, ui.scrollers, ui.targets = {}, {}, {}
  ui.slid = 0
  ui.heights = {}
  return ui
end

function UI:resize(zone)
  zone = zone or {}
  self.zone = { x = zone.x or 0, y = zone.y or 0, w = zone.w or LCD_W or 480, h = zone.h or LCD_H or 320 }
  self.t = B.tokens(self.zone.w, self.zone.h)
end

-- Starts a frame: event and touchState as run() (or a widget's
-- refresh) got them; a widget passes its zone, which can change. Pass
-- event 0 to draw without taking input (while waiting for a reply).
function UI:frame(event, touch, zone)
  local z = self.zone
  if zone and (zone.w ~= z.w or zone.h ~= z.h or (zone.x or 0) ~= z.x or (zone.y or 0) ~= z.y) then
    self:resize(zone)
    z = self.zone
  end
  self.event, self.touch = event or 0, touch
  self.hits, self.scrollers, self.targets = {}, {}, {}
  self.capture, self.modalAt, self.modalCancel, self.backfn = nil, nil, nil, nil
  self.auto = 0
  self.paged = false
  -- a widget in its zone sets ui.clear = false: its tiles sit on the
  -- main view's background
  if self.clear ~= false then lcd.drawFilledRectangle(z.x, z.y, z.w, z.h, self.t.page) end
end

-- The height of a line of text in font f (lcd.sizeText where there is one).
function UI:lineH(f)
  f = f or 0
  local h = self.heights[f]
  if not h then
    if lcd.sizeText then
      local _
      _, h = lcd.sizeText("Ag", f)
    end
    h = h or (f == (SMLSIZE or -1) and 15 or 20)
    self.heights[f] = h
  end
  return h
end

-- Text in r, centred top to bottom. o: color (a token's value), font,
-- bold, align ("left", "right", "center"), pad (from the side).
function UI:text(r, s, o)
  o = o or {}
  local t = self.t
  local f = o.font or t.font
  local flags = (o.color or t.text) + f + (o.bold and (BOLD or 0) or 0)
  local pad = o.pad or t.pad
  local x = r.x + pad
  if o.align == "right" then
    x, flags = r.x + r.w - pad, flags + (RIGHT or 0)
  elseif o.align == "center" then
    x, flags = r.x + math.floor(r.w / 2), flags + (CENTER or 0)
  end
  lcd.drawText(x, r.y + math.floor((r.h - self:lineH(f)) / 2), s, flags)
end

---------------------------------------------------------------- input

-- A tap target on top of everything registered before it this frame;
-- id: the focus target it belongs to, if any.
function UI:hit(r, fn, id)
  self.hits[#self.hits + 1] = { r.x, r.y, r.w, r.h, fn, id }
end

-- A focus target: spec = { id, key = fn(e) -> taken, enter = fn,
-- arrive = fn(dir) when the roller moves focus onto it }. Returns its
-- id: the one given or one by drawing order.
function UI:target(spec)
  self.auto = self.auto + 1
  spec.id = spec.id or ("#" .. self.auto)
  self.targets[#self.targets + 1] = spec
  if self.focus == nil then self.focus = spec.id end
  return spec.id
end

function UI:focused(id) return self.focus == id end

-- Forget the focus: the next frame starts at the first target.
function UI:reset() self.focus, self.under = nil, nil end

-- What's drawn from here on is a popup: only it takes focus and taps.
-- EXIT runs cancel; a tap outside runs outside (nothing if not given).
function UI:modal(cancel, outside)
  local z = self.zone
  self.modalAt = #self.targets
  self.modalCancel = cancel
  if not self.inModal then self.under, self.focus = self.focus, nil end
  self.inModal = true
  self:hit(z, outside or function() end)
  self.scrollers[#self.scrollers + 1] = { z.x, z.y, z.w, z.h, function() end }
end

local function inside(h, x, y)
  return x >= h[1] and x < h[1] + h[3] and y >= h[2] and y < h[2] + h[4]
end

local function topmost(list, x, y)
  for i = #list, 1, -1 do
    if inside(list[i], x, y) then return list[i] end
  end
  return nil
end

-- Ends the frame: draws the toasts, then the event goes to a view.
function UI:done()
  local e, t = self.event, self.touch
  self.event = 0
  draw_toasts(self)

  -- Which targets can have focus: a popup's, if one is open. Closing
  -- it gives back the focus that was under it.
  local list = self.targets
  if self.modalAt then
    list = {}
    for i = self.modalAt + 1, #self.targets do list[#list + 1] = self.targets[i] end
  elseif self.inModal then
    self.inModal, self.focus, self.under = false, self.under, nil
  end
  local fi
  for i, g in ipairs(list) do
    if g.id == self.focus then fi = i end
  end
  if not fi and #list > 0 then
    fi, self.focus = 1, list[1].id
  end

  if e == 0 then return end
  if t ~= nil then
    if is(e, EVT_TOUCH_FIRST) then
      self.slid = 0
    elseif is(e, EVT_TOUCH_SLIDE) then
      local s = topmost(self.scrollers, t.startX or t.x, t.startY or t.y)
      if s then
        self.slid = self.slid + (t.slideY or 0)
        local step = self.t.rowH
        while math.abs(self.slid) >= step do
          local d = self.slid > 0 and -1 or 1
          self.slid = self.slid + d * step
          s[5](d)
        end
      end
    elseif is(e, EVT_TOUCH_TAP) then
      local h = topmost(self.hits, t.x, t.y)
      if h then
        if h[6] then self.focus = h[6] end
        h[5]()
      end
    end
    return
  end

  if self.capture and self.capture(e) then return end
  local g = fi and list[fi]
  if g and g.key and g.key(e) then return end
  local d = key_dir(e)
  if d ~= 0 then
    local n = fi and list[fi + d]
    if n then
      self.focus = n.id
      if n.arrive then n.arrive(d) end
    end
    return
  end
  if is(e, EVT_VIRTUAL_ENTER) then
    if g and g.enter then g.enter() end
    return
  end
  if is(e, EVT_VIRTUAL_EXIT) then
    if self.modalAt then
      if self.modalCancel then self.modalCancel() end
    elseif self.backfn then
      self.backfn()
    end
  end
end

---------------------------------------------------------------- toast

-- A short message that floats at the top right, over everything, for
-- 3 s: it slides in, a bar shows the time left, a tap dismisses it. Up
-- to three stack, the newest on top. kind: "info" (default, FOCUS),
-- "ok" (EDIT) or "warn" (WARNING).
local TOAST_T = 300 -- 10 ms ticks
local KIND = { info = "sel", ok = "edit", warn = "warn" }

function UI:toast(s, kind)
  self.toasts = self.toasts or {}
  s = tostring(s)
  for i = #self.toasts, 1, -1 do -- the same one again: it starts over, on top
    if self.toasts[i].s == s then table.remove(self.toasts, i) end
  end
  self.toasts[#self.toasts + 1] = { s = s, kind = kind or "info", at = getTime() }
  if #self.toasts > 3 then table.remove(self.toasts, 1) end
end

-- True while a toast is up.
function UI:toasting()
  local list, now = self.toasts, getTime()
  if not list then return false end
  for i = #list, 1, -1 do
    if now - list[i].at >= TOAST_T then table.remove(list, i) end
  end
  return #list > 0
end

draw_toasts = function(ui)
  if not ui:toasting() then return end
  local t, z, list, now = ui.t, ui.zone, ui.toasts, getTime()
  local f = t.font
  local h = ui:lineH(f) + (t.small and 8 or 14)
  local y = z.y + (ui.paged and t.headH or 0) + t.gap
  local w = 120 -- one width for the stack: the widest
  for _, o in ipairs(list) do w = math.max(w, ui:textW(o.s, f + (BOLD or 0)) + 2 * t.pad) end
  w = math.min(w, z.w - 2 * t.gap)
  for i = #list, 1, -1 do
    local o = list[i]
    local age = now - o.at
    local slide = age < 15 and math.floor((15 - age) * (w + t.gap) / 15) or 0
    local r = { x = z.x + z.w - t.gap - w + slide, y = y, w = w, h = h }
    lcd.drawFilledRectangle(r.x, r.y, r.w, r.h, t[KIND[o.kind] or "sel"])
    ui:text({ x = r.x, y = r.y, w = r.w, h = r.h - 2 }, o.s, { color = t.onSel, bold = true })
    lcd.drawFilledRectangle(r.x, r.y + r.h - 2, math.floor(r.w * (TOAST_T - age) / TOAST_T), 2, t.onSel)
    ui:hit(r, function()
      for j = #list, 1, -1 do
        if list[j] == o then table.remove(list, j) end
      end
    end)
    y = y + h + t.gap
  end
end

---------------------------------------------------------------- page

-- A page: the title bar at the top of the area. o: back (fn: "<" and
-- EXIT), right (small text at the right), foot (false: no footer).
-- Returns the body and footer rectangles. A new title starts the focus
-- over.
function UI:page(title, o)
  o = o or {}
  local t, z = self.t, self.zone
  if title ~= self.title then
    self.title = title
    self:reset()
  end
  self.paged = true
  local parts = L.rows(z, { t.headH, "*", o.foot == false and 0 or t.footH })
  local r = parts[1]
  lcd.drawFilledRectangle(r.x, r.y, r.w, r.h, t.head)
  local x = r.x
  if o.back then
    self:text({ x = r.x, y = r.y, w = 30, h = r.h }, "<", { color = t.onHead, bold = true, align = "center", pad = 0 })
    self:hit({ x = r.x, y = r.y, w = math.min(80, r.w), h = r.h }, o.back)
    self.backfn = o.back
    x = r.x + 26
  end
  self:text({ x = x, y = r.y, w = r.w - (x - r.x), h = r.h }, title, { color = t.onHead, bold = true })
  if o.right then
    self:text(r, o.right, { color = t.onHead, font = SMLSIZE or 0, align = "right" })
  end
  return parts[2], o.foot ~= false and parts[3] or nil
end

-- A footer: busy if given, else s.
function UI:footer(r, s, busy)
  local t = self.t
  if busy then s = busy end
  lcd.drawFilledRectangle(r.x, r.y, r.w, r.h, t.surface)
  lcd.drawFilledRectangle(r.x, r.y, r.w, 1, t.border)
  if s then self:text(r, s) end
end

---------------------------------------------------------------- rows and lists

-- One row in r: label left, value right. state nil, "sel", "edit" or
-- "on". o: nav (a ">"), dim (greyed label).
function UI:row(r, label, value, state, o)
  o = o or {}
  local t = self.t
  local bg, col = t.surface, t.text
  if state == "sel" then bg, col = t.sel, t.onSel
  elseif state == "edit" then bg, col = t.edit, t.onEdit
  elseif state == "on" then bg, col = t.on, t.onOn end
  lcd.drawFilledRectangle(r.x, r.y, r.w, r.h, bg)
  lcd.drawFilledRectangle(r.x, r.y + r.h - 1, r.w, 1, t.border)
  self:text(r, label, { color = (o.dim and not state) and t.dim or col })
  local vr = r
  if o.nav then
    self:text(r, ">", { color = col, align = "right" })
    vr = { x = r.x, y = r.y, w = r.w - 18, h = r.h }
  end
  if value then self:text(vr, value, { color = col, align = "right" }) end
end

local function scrollbar(ui, r, n, rows, top)
  if n <= rows then return end
  local t = ui.t
  local len = math.max(12, math.floor(r.h * rows / n))
  local pos = math.floor((r.h - len) * (top - 1) / (n - rows))
  lcd.drawFilledRectangle(r.x + r.w - 4, r.y, 4, r.h, t.border)
  lcd.drawFilledRectangle(r.x + r.w - 4, r.y + pos, 4, len, t.sel)
end

-- A scrolling list in r. ctl = B.list(n), kept by the script (set ctl.n
-- if n changes). row(i) returns { label, value, on = fn, edit, nav, dim }:
-- on runs on ENTER or a tap. o: id (the focus target's), mark (index
-- shown "on").
function UI:list(ctl, r, row, o)
  o = o or {}
  local t = self.t
  local rows = math.max(1, math.floor(r.h / t.rowH))
  ctl:fit(rows)
  local n = ctl.n
  local id = self:target({
    id = o.id,
    key = function(e)
      local d = key_dir(e)
      return d ~= 0 and ctl:move(d)
    end,
    enter = function()
      if n == 0 then return end
      local it = row(ctl.sel)
      if it.on then it.on() end
    end,
    arrive = function(d) ctl:select(d > 0 and 1 or math.max(1, n)) end,
  })
  local focused = self.focus == id
  local w = n > rows and r.w - 6 or r.w
  for i = ctl.top, math.min(n, ctl.top + rows - 1) do
    local it = row(i)
    local rr = { x = r.x, y = r.y + (i - ctl.top) * t.rowH, w = w, h = t.rowH }
    local state = it.edit and "edit" or ((focused and i == ctl.sel) and "sel" or (o.mark == i and "on" or nil))
    self:row(rr, it[1], it[2], state, it)
    self:hit(rr, function()
      ctl:select(i)
      if it.on then it.on() end
    end, id)
  end
  scrollbar(self, { x = r.x, y = r.y, w = r.w, h = rows * t.rowH }, n, rows, ctl.top)
  self.scrollers[#self.scrollers + 1] = { r.x, r.y, r.w, r.h, function(d) ctl:scroll(d) end }
  return id
end

---------------------------------------------------------------- buttons, bars, tiles

-- A button in r. o: on (fn), checked (shown "on"), id, focus (false:
-- not a focus target, e.g. a stepper's).
function UI:button(r, label, o)
  o = o or {}
  local t = self.t
  local id
  if o.focus ~= false then id = self:target({ id = o.id, enter = o.on }) end
  local b = L.inset(r, math.floor(t.gap / 2))
  lcd.drawFilledRectangle(b.x, b.y, b.w, b.h, o.checked and t.on or t.surface)
  local focused = id ~= nil and self.focus == id
  if focused then
    lcd.drawRectangle(b.x, b.y, b.w, b.h, t.sel, 2)
  else
    lcd.drawRectangle(b.x, b.y, b.w, b.h, t.border)
  end
  self:text(b, label, { color = o.checked and t.onOn or t.ctrl, align = "center", pad = 0, bold = focused })
  if o.on then self:hit(r, o.on, id) end
  return id
end

-- A card: a surface with a border, for content on a page (text never
-- sits on the page itself). Returns the inside, padded.
function UI:card(r)
  local t = self.t
  lcd.drawFilledRectangle(r.x, r.y, r.w, r.h, t.surface)
  lcd.drawRectangle(r.x, r.y, r.w, r.h, t.border)
  return L.inset(r, t.pad, t.gap)
end

-- The width of s in font f (0 where lcd.sizeText is missing).
function UI:textW(s, f)
  if not lcd.sizeText then return 0 end
  return (lcd.sizeText(tostring(s), f or 0))
end

-- A bar in r: v from lo to hi; across zero (lo < 0 < hi) it fills from
-- zero. o: color (default the selection's), label and value (shown
-- beside the track, so never on top of the fill).
function UI:bar(r, v, lo, hi, o)
  o = o or {}
  local t = self.t
  local sf = SMLSIZE or 0
  local tr = r
  if o.label or o.value then
    lcd.drawFilledRectangle(r.x, r.y, r.w, r.h, t.surface)
    lcd.drawRectangle(r.x, r.y, r.w, r.h, t.border)
    local pad = math.min(t.pad, 6)
    local lw = o.label and self:textW(o.label, sf) + 2 * pad or pad
    local vw = o.value and self:textW(o.value, sf) + 2 * pad or pad
    if o.label then self:text({ x = r.x, y = r.y, w = lw, h = r.h }, o.label, { font = sf, pad = pad }) end
    if o.value then self:text(r, o.value, { font = sf, pad = pad, align = "right" }) end
    local m = math.floor(r.h / 4)
    tr = { x = r.x + lw, y = r.y + m, w = math.max(4, r.w - lw - vw), h = math.max(4, r.h - 2 * m) }
  end
  r = tr
  lcd.drawFilledRectangle(r.x, r.y, r.w, r.h, t.surface)
  lcd.drawRectangle(r.x, r.y, r.w, r.h, t.border)
  if hi > lo then
    local iw = r.w - 4
    local function at(x) return math.floor(iw * (clamp(x, lo, hi) - lo) / (hi - lo)) end
    local a, b = 0, at(v)
    if lo < 0 and hi > 0 then
      a = at(0)
      if b < a then a, b = b, a end
      lcd.drawFilledRectangle(r.x + 2 + at(0), r.y + 1, 1, r.h - 2, t.border)
    end
    lcd.drawFilledRectangle(r.x + 2 + a, r.y + 2, b - a, r.h - 4, o.color or t.sel)
  end
end

-- A progress bar: v of max.
function UI:progress(r, v, max, o)
  self:bar(r, v, 0, max, o)
end

-- A tile: a label and a big value, for dashboards and widgets. The
-- value's font is the biggest that fits. o: unit, color (the value's),
-- on (fn: a tap, and a focus target), id.
local BIG = { "DBLSIZE", "MIDSIZE", "", "SMLSIZE" }
function UI:tile(r, label, value, o)
  o = o or {}
  local t = self.t
  local id
  if o.on then id = self:target({ id = o.id, enter = o.on }) end
  lcd.drawFilledRectangle(r.x, r.y, r.w, r.h, t.surface)
  if id and self.focus == id then
    lcd.drawRectangle(r.x, r.y, r.w, r.h, t.sel, 2)
  else
    lcd.drawRectangle(r.x, r.y, r.w, r.h, t.border)
  end
  local sf = SMLSIZE or 0
  local lh = self:lineH(sf)
  local pad = math.min(t.pad, 6)
  local showLabel = r.h >= lh * 2 + 4
  if showLabel then lcd.drawText(r.x + pad, r.y + 2, label, t.dim + sf) end
  local top = showLabel and r.y + lh or r.y
  local area = { x = r.x, y = top, w = r.w, h = r.y + r.h - top }
  local s = tostring(value)
  local unitW = 0
  if o.unit and lcd.sizeText then unitW = (lcd.sizeText(" " .. o.unit, sf)) end
  local f = 0
  for _, name in ipairs(BIG) do
    f = name == "" and 0 or (_G[name] or 0)
    local w = lcd.sizeText and (lcd.sizeText(s, f)) or 0
    if self:lineH(f) <= area.h and w + unitW + 2 * pad <= area.w then break end
  end
  local vh = self:lineH(f)
  local vy = area.y + math.floor((area.h - vh) / 2)
  lcd.drawText(r.x + r.w - pad - unitW, vy, s, (o.color or t.text) + f + (RIGHT or 0))
  if o.unit then
    lcd.drawText(r.x + r.w - pad, vy + vh - lh, o.unit, t.dim + sf + (RIGHT or 0))
  end
  if o.on then self:hit(r, o.on, id) end
  return id
end

---------------------------------------------------------------- editing, popups

local STEPS = { -100, -10, -1, 1, 10, 100 }

-- Number editing in r (a footer): step buttons, Cancel and Set; the
-- roller steps too, faster when held. num = B.number{...}. o: set(),
-- cancel(), steps. Takes the keys while it's drawn.
function UI:stepper(num, r, o)
  local t = self.t
  local steps = o.steps or STEPS
  lcd.drawFilledRectangle(r.x, r.y, r.w, r.h, t.border)
  local spec = {}
  for i = 1, #steps do spec[i] = "*" end
  spec[#spec + 1] = "2*"
  spec[#spec + 1] = "2*"
  local cells = L.cols(r, spec)
  for i, s in ipairs(steps) do
    self:button(cells[i], (s > 0 and "+" or "") .. s, { focus = false, on = function() num:add(s) end })
  end
  self:button(cells[#steps + 1], "Cancel", { focus = false, on = o.cancel })
  self:button(cells[#steps + 2], "Set", { focus = false, checked = true, on = o.set })
  self.capture = function(e)
    if num:key(e) then return true end
    if is(e, EVT_VIRTUAL_ENTER) then o.set() return true end
    if is(e, EVT_VIRTUAL_EXIT) then o.cancel() return true end
    return key_dir(e) ~= 0 -- the roller is the value's while editing
  end
end

-- A popup's box: surface, border, a title bar if title. Returns the
-- area under the title.
function UI:box(r, title)
  local t = self.t
  lcd.drawFilledRectangle(r.x, r.y, r.w, r.h, t.surface)
  lcd.drawRectangle(r.x, r.y, r.w, r.h, t.border, 2)
  if not title then return L.inset(r, 2) end
  local parts = L.rows(L.inset(r, 2), { t.headH, "*" })
  lcd.drawFilledRectangle(parts[1].x, parts[1].y, parts[1].w, parts[1].h, t.head)
  self:text(parts[1], title, { color = t.onHead, bold = true })
  return parts[2]
end

-- Choices over the screen. ch = B.choice(labels, current). o: title,
-- pick(i), cancel(). A tap outside or EXIT cancels.
function UI:choices(ch, o)
  local t, z = self.t, self.zone
  self:modal(o.cancel, o.cancel)
  local n = #ch.labels
  local fit = math.floor((z.h - 2 * t.gap - t.headH - 4) / t.rowH)
  local rows = clamp(n, 1, math.min(6, math.max(1, fit)))
  local w = math.min(z.w - 2 * t.gap, math.max(240, math.floor(z.w * 0.7)))
  local r = L.center(z, w, t.headH + rows * t.rowH + 4)
  local body = self:box(r, o.title)
  self:list(ch.list, body, function(i)
    return { ch.labels[i], i == ch.current and "now" or nil, on = function() o.pick(i) end }
  end)
end

-- A question over the screen: lines of text, buttons = { { label, fn },
-- ... }. o: title, cancel() (EXIT; default nothing). The roller moves
-- between the buttons; nothing behind takes taps, and a tap outside
-- does nothing (a stray tap never answers the question).
function UI:dialog(lines, buttons, o)
  o = o or {}
  local t, z = self.t, self.zone
  self:modal(o.cancel)
  local lh = self:lineH(t.font)
  local btnH = t.small and 26 or 44
  local h = (o.title and t.headH or 0) + #lines * (lh + 4) + btnH + 3 * t.gap + 8
  local r = L.center(z, math.min(400, z.w - 2 * t.gap), h)
  local body = L.inset(self:box(r, o.title), t.gap)
  local parts = L.rows(body, { "*", btnH })
  for i, s in ipairs(lines) do
    self:text({ x = body.x, y = body.y + (i - 1) * (lh + 4), w = body.w, h = lh + 4 }, s)
  end
  local spec = {}
  for i = 1, #buttons do spec[i] = "*" end
  for i, c in ipairs(L.cols(parts[2], spec, t.gap)) do
    self:button(c, buttons[i][1], { on = buttons[i][2] })
  end
end

return B
