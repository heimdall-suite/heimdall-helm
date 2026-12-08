-- heimdall-radio UI blocks for colour EdgeTX radios.
--
-- A product ships its own copy of this file in its own script folder
-- (see README.md), loads it with loadScript and makes a kit:
--
--   local B = loadScript("/SCRIPTS/TOOLS/HELM/blocks.lua")()
--   local k = B.new()                  -- the whole screen; or B.new{ x, y, w, h }
--
-- Immediate mode: every run(), the script draws the screen from its own
-- state, block by block, and the blocks take the input:
--
--   k:frame(event, touchState)         -- clears, starts a frame
--   k:title("Helm", { back = leave })  -- EXIT and "<" call back
--   k:list(st, n, row, { focus = true }) -- the roller and taps move st.sel
--   k:footer("hint")
--   k:done()                           -- hands the frame's input to a block
--
-- Taps go to what was drawn last at that spot (a popup over a list).
-- Keys go to the block drawn with focus (the last one if several), and
-- EXIT, if that block doesn't take it, to the title's back. Dragging
-- scrolls the list under the finger.
--
-- Colours are the radio theme's (COLOR_THEME_*), so a script looks like
-- EdgeTX itself. Rows are 36 px, big enough to tap.
local B = { VERSION = 1 }
B.__index = B

local ROW_H, HEAD_H, FOOT_H = 36, 32, 34
B.ROW_H, B.HEAD_H, B.FOOT_H = ROW_H, HEAD_H, FOOT_H

local function theme()
  return {
    text = COLOR_THEME_PRIMARY1 or 0,
    light = COLOR_THEME_PRIMARY2 or 0, -- text on head, focus and edit
    head = COLOR_THEME_SECONDARY1 or 0,
    line = COLOR_THEME_SECONDARY2 or 0,
    bg = COLOR_THEME_SECONDARY3 or 0,
    focus = COLOR_THEME_FOCUS or 0,
    edit = COLOR_THEME_EDIT or 0,
    dim = COLOR_THEME_DISABLED or 0,
  }
end

local function clamp(v, lo, hi)
  if v < lo then return lo end
  if v > hi then return hi end
  return v
end

-- A kit for one area of the screen: the whole of it by default.
function B.new(area)
  area = area or {}
  local k = setmetatable({}, B)
  k.x, k.y = area.x or 0, area.y or 0
  k.w, k.h = area.w or LCD_W or 480, area.h or LCD_H or 320
  k.c = theme()
  k.hits, k.scrollers = {}, {}
  k.event = 0
  k.slid, k.reps = 0, 0
  return k
end

-- The parts of the area: head (title), body, foot (footer or stepper).
function B:head() return { x = self.x, y = self.y, w = self.w, h = HEAD_H } end
function B:foot() return { x = self.x, y = self.y + self.h - FOOT_H, w = self.w, h = FOOT_H } end
function B:body()
  return { x = self.x, y = self.y + HEAD_H + 2, w = self.w, h = self.h - HEAD_H - FOOT_H - 2 }
end

---------------------------------------------------------------- frame

-- Starts a frame: event and touchState as run() got them. Pass event 0
-- to draw without taking input (while waiting for a reply, say).
function B:frame(event, touch)
  self.event, self.touch = event or 0, touch
  self.hits, self.scrollers = {}, {}
  self.keyfn, self.backfn = nil, nil
  if self.x == 0 and self.y == 0 and self.w == (LCD_W or 480) and self.h == (LCD_H or 320) then
    lcd.clear(self.c.bg)
  else
    lcd.drawFilledRectangle(self.x, self.y, self.w, self.h, self.c.bg)
  end
end

-- A tap target, on top of everything registered before it this frame.
function B:hit(r, fn)
  self.hits[#self.hits + 1] = { r.x, r.y, r.w, r.h, fn }
end

-- Blocks what's under r from taps (a popup's background).
function B:shield(r)
  self:hit(r, function() end)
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

-- A held key's step: 1, then 10 after a while, then 100. Pass the
-- event; a key that isn't a repeat starts over.
function B:accel(event)
  local rept = event == EVT_VIRTUAL_INC_REPT or event == EVT_VIRTUAL_DEC_REPT
    or event == EVT_VIRTUAL_NEXT_REPT or event == EVT_VIRTUAL_PREV_REPT
  self.reps = rept and self.reps + 1 or 0
  return self.reps > 30 and 100 or (self.reps > 10 and 10 or 1)
end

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

-- Ends the frame: the event goes to a block.
function B:done()
  local e, t = self.event, self.touch
  self.event = 0
  if e == 0 then return end
  if t ~= nil then
    if is(e, EVT_TOUCH_FIRST) then
      self.slid = 0
    elseif is(e, EVT_TOUCH_SLIDE) then
      local s = topmost(self.scrollers, t.startX or t.x, t.startY or t.y)
      if s then
        self.slid = self.slid + (t.slideY or 0)
        while math.abs(self.slid) >= ROW_H do
          local d = self.slid > 0 and -1 or 1
          self.slid = self.slid + d * ROW_H
          s[5](d)
        end
      end
    elseif is(e, EVT_TOUCH_TAP) then
      local h = topmost(self.hits, t.x, t.y)
      if h then h[5]() end
    end
    return
  end
  if self.keyfn and self.keyfn(e) then return end
  if is(e, EVT_VIRTUAL_EXIT) and self.backfn then self.backfn() end
end

---------------------------------------------------------------- text

-- style: nil (body), "dim", "light", "bold", "small"; align "right" or "center".
function B:text(x, y, s, style, align)
  local c = self.c
  local f = c.text
  if style == "dim" then f = c.dim
  elseif style == "light" then f = c.light
  elseif style == "bold" then f = c.text + BOLD
  elseif style == "small" then f = c.dim + SMLSIZE end
  if align == "right" then f = f + RIGHT elseif align == "center" then f = f + CENTER end
  lcd.drawText(x, y, s, f)
end

---------------------------------------------------------------- toast

-- A short message in the footer for 3 s.
function B:toast(s)
  self.toastText, self.toastAt = s, getTime()
end

function B:toasting()
  return self.toastText ~= nil and getTime() - self.toastAt < 300
end

---------------------------------------------------------------- title, footer

-- opts: back (fn: "<" and EXIT), right (small text at the right).
function B:title(s, opts)
  opts = opts or {}
  local r, c = self:head(), self.c
  lcd.drawFilledRectangle(r.x, r.y, r.w, r.h, c.head)
  local x = r.x + 10
  if opts.back then
    lcd.drawText(x, r.y + 6, "<", c.light + BOLD)
    self:hit({ x = r.x, y = r.y, w = 60, h = r.h }, opts.back)
    self.backfn = opts.back
    x = x + 24
  end
  lcd.drawText(x, r.y + 6, s, c.light + BOLD)
  if opts.right then lcd.drawText(r.x + r.w - 10, r.y + 8, opts.right, c.light + SMLSIZE + RIGHT) end
end

-- A toast if there is one, else `busy` if given, else s.
function B:footer(s, busy)
  local r, c = self:foot(), self.c
  if self:toasting() then s = self.toastText end
  if busy then s = busy end
  lcd.drawLine(r.x, r.y, r.x + r.w - 1, r.y, SOLID, c.line)
  if s then lcd.drawText(r.x + 12, r.y + 8, s, c.text) end
end

---------------------------------------------------------------- list

local function scrollbar(k, r, n, rows, top)
  if n <= rows then return end
  local h = rows * ROW_H - 2
  local len = math.max(16, math.floor(h * rows / n))
  local pos = math.floor((h - len) * (top - 1) / (n - rows))
  lcd.drawFilledRectangle(r.x + r.w - 8, r.y, 4, h, k.c.line)
  lcd.drawFilledRectangle(r.x + r.w - 8, r.y + pos, 4, len, k.c.focus)
end

-- One row in r: label left, value right. state nil, "sel" or "edit".
-- opts: nav (a ">" after the value), dim (greyed label), note (small
-- text after the label).
function B:row(r, label, value, state, opts)
  opts = opts or {}
  local c = self.c
  local col = c.text
  if state then
    lcd.drawFilledRectangle(r.x, r.y, r.w, r.h - 2, state == "edit" and c.edit or c.focus)
    col = c.light
  end
  lcd.drawText(r.x + 12, r.y + 8, label, (opts.dim and not state) and c.dim or col)
  local rx = r.x + r.w - 12
  if opts.nav then
    lcd.drawText(rx, r.y + 8, ">", col + RIGHT)
    rx = rx - 22
  end
  if value then lcd.drawText(rx, r.y + 8, value, col + RIGHT) end
end

-- A scrolling list of n rows. st = { sel, top }, kept by the caller.
-- row(i) returns { label, value, on = fn, edit = bool, nav, dim }: on
-- runs on ENTER or a tap (after st.sel moves to the row). opts: rect
-- (default the body), focus (default true).
function B:list(st, n, row, opts)
  opts = opts or {}
  local r = opts.rect or self:body()
  local rows = math.max(1, math.floor(r.h / ROW_H))
  st.sel = clamp(st.sel or 1, 1, math.max(1, n))
  st.top = st.top or 1
  if st.sel < st.top then st.top = st.sel end
  if st.sel > st.top + rows - 1 then st.top = st.sel - rows + 1 end
  st.top = clamp(st.top, 1, math.max(1, n - rows + 1))
  local focus = opts.focus ~= false
  local w = n > rows and r.w - 10 or r.w
  for i = st.top, math.min(n, st.top + rows - 1) do
    local it = row(i)
    local rr = { x = r.x, y = r.y + (i - st.top) * ROW_H, w = w, h = ROW_H }
    local state = it.edit and "edit" or ((focus and i == st.sel) and "sel" or nil)
    self:row(rr, it[1], it[2], state, it)
    self:hit({ x = r.x, y = rr.y, w = r.w, h = ROW_H }, function()
      st.sel = i
      if it.on then it.on() end
    end)
  end
  scrollbar(self, r, n, rows, st.top)
  self.scrollers[#self.scrollers + 1] = { r.x, r.y, r.w, r.h, function(d)
    st.top = clamp(st.top + d, 1, math.max(1, n - rows + 1))
    st.sel = clamp(st.sel, st.top, math.min(n, st.top + rows - 1))
  end }
  if focus then
    self.keyfn = function(e)
      local d = key_dir(e)
      if d ~= 0 then
        st.sel = clamp(st.sel + d, 1, math.max(1, n))
        return true
      end
      if is(e, EVT_VIRTUAL_ENTER) and n > 0 then
        local it = row(st.sel)
        if it.on then it.on() end
        return true
      end
      return false
    end
  end
end

---------------------------------------------------------------- buttons

-- A button in r. opts: primary (filled), on (fn).
function B:button(r, label, opts)
  opts = opts or {}
  local c = self.c
  if opts.primary then
    lcd.drawFilledRectangle(r.x + 2, r.y + 2, r.w - 4, r.h - 4, c.focus)
  else
    lcd.drawRectangle(r.x + 2, r.y + 2, r.w - 4, r.h - 4, c.line)
  end
  local col = opts.primary and c.light or c.text
  if opts.onDark and not opts.primary then col = c.light end
  lcd.drawText(r.x + math.floor(r.w / 2), r.y + math.floor(r.h / 2) - 10, label, col + CENTER)
  if opts.on then self:hit(r, opts.on) end
end

-- A progress bar in r: v of max.
function B:progress(r, v, max)
  local c = self.c
  lcd.drawRectangle(r.x, r.y, r.w, r.h, c.line)
  if max > 0 then
    lcd.drawFilledRectangle(r.x + 2, r.y + 2, math.floor((r.w - 4) * clamp(v, 0, max) / max), r.h - 4, c.focus)
  end
end

---------------------------------------------------------------- stepper

-- Number editing in the footer: step buttons, Cancel and Set; the
-- roller steps too (faster when held). opts: steps (default -100 to
-- +100), step(n), cancel(), set(). Takes the keys.
local STEPS = { -100, -10, -1, 1, 10, 100 }
function B:stepper(opts)
  local r, c = self:foot(), self.c
  local steps = opts.steps or STEPS
  lcd.drawFilledRectangle(r.x, r.y, r.w, r.h, c.line)
  local bw = math.floor((r.w - 180) / #steps)
  for i = 1, #steps do
    local s = steps[i]
    self:button({ x = r.x + (i - 1) * bw, y = r.y, w = bw, h = r.h }, (s > 0 and "+" or "") .. s,
      { onDark = true, on = function() opts.step(s) end })
  end
  local x = r.x + #steps * bw
  self:button({ x = x, y = r.y, w = 90, h = r.h }, "Cancel", { onDark = true, on = opts.cancel })
  self:button({ x = x + 90, y = r.y, w = r.w - (x + 90 - r.x), h = r.h }, "Set", { primary = true, on = opts.set })
  self.keyfn = function(e)
    local d = value_dir(e)
    if d ~= 0 then
      opts.step(d * self:accel(e))
      return true
    end
    if is(e, EVT_VIRTUAL_ENTER) then opts.set() return true end
    if is(e, EVT_VIRTUAL_EXIT) then opts.cancel() return true end
    return false
  end
end

---------------------------------------------------------------- popups

local POP_ROWS = 6

local function box(k, r, title)
  local c = k.c
  lcd.drawFilledRectangle(r.x, r.y, r.w, r.h, c.bg)
  lcd.drawRectangle(r.x, r.y, r.w, r.h, c.line, 2)
  if title then
    lcd.drawFilledRectangle(r.x, r.y, r.w, 32, c.head)
    lcd.drawText(r.x + 12, r.y + 6, title, c.light + BOLD)
  end
end

-- A list of choices over the screen. st = { idx, top }, kept by the
-- caller; labels: the choices' text. opts: current (index marked
-- "now"), pick(i), cancel(). A tap outside the box cancels. Takes the keys.
function B:choices(st, title, labels, opts)
  local n = #labels
  local rows = math.min(POP_ROWS, math.max(1, n))
  local h = 34 + rows * ROW_H + 4
  local r = { x = self.x + math.floor((self.w - 340) / 2), y = self.y + math.max(8, math.floor((self.h - h) / 2)),
    w = 340, h = h }
  self:hit({ x = self.x, y = self.y, w = self.w, h = self.h }, opts.cancel)
  box(self, r, title)
  self:shield(r)
  st.idx = clamp(st.idx or 1, 1, math.max(1, n))
  st.top = st.top or 1
  if st.idx < st.top then st.top = st.idx end
  if st.idx > st.top + rows - 1 then st.top = st.idx - rows + 1 end
  st.top = clamp(st.top, 1, math.max(1, n - rows + 1))
  local lr = { x = r.x + 2, y = r.y + 34, w = r.w - 4, h = rows * ROW_H }
  for i = st.top, math.min(n, st.top + rows - 1) do
    local rr = { x = lr.x, y = lr.y + (i - st.top) * ROW_H, w = n > rows and lr.w - 10 or lr.w, h = ROW_H }
    self:row(rr, labels[i], i == opts.current and "now" or nil, i == st.idx and "sel" or nil)
    self:hit({ x = lr.x, y = rr.y, w = lr.w, h = ROW_H }, function() opts.pick(i) end)
  end
  scrollbar(self, lr, n, rows, st.top)
  self.scrollers[#self.scrollers + 1] = { lr.x, lr.y, lr.w, lr.h, function(d)
    st.top = clamp(st.top + d, 1, math.max(1, n - rows + 1))
    st.idx = clamp(st.idx, st.top, math.min(n, st.top + rows - 1))
  end }
  self.keyfn = function(e)
    local d = key_dir(e)
    if d == 0 then d = value_dir(e) end
    if d ~= 0 then
      st.idx = clamp(st.idx + d, 1, n)
      return true
    end
    if is(e, EVT_VIRTUAL_ENTER) then opts.pick(st.idx) return true end
    if is(e, EVT_VIRTUAL_EXIT) then opts.cancel() return true end
    return false
  end
end

-- A question with buttons over the screen. st = { sel }, kept by the
-- caller; lines: text; buttons: { { label, fn }, ... }, each with its fn. opts: cancel()
-- (EXIT). Nothing behind it takes taps. Takes the keys.
function B:dialog(st, lines, buttons, opts)
  opts = opts or {}
  self:shield({ x = self.x, y = self.y, w = self.w, h = self.h })
  local w, h = math.min(400, self.w - 20), 200
  local r = { x = self.x + math.floor((self.w - w) / 2), y = self.y + math.floor((self.h - h) / 2), w = w, h = h }
  box(self, r)
  for i = 1, #lines do lcd.drawText(r.x + 16, r.y + 4 + i * 28, lines[i], self.c.text) end
  local n = #buttons
  st.sel = clamp(st.sel or 1, 1, n)
  local bw = math.floor((w - 16) / n)
  for i = 1, n do
    self:button({ x = r.x + 8 + (i - 1) * bw, y = r.y + h - 56, w = bw, h = 48 }, buttons[i][1],
      { primary = i == st.sel, on = buttons[i][2] })
  end
  self.keyfn = function(e)
    local d = key_dir(e)
    if d ~= 0 then
      st.sel = clamp(st.sel + d, 1, n)
      return true
    end
    if is(e, EVT_VIRTUAL_ENTER) then buttons[st.sel][2]() return true end
    if is(e, EVT_VIRTUAL_EXIT) then
      if opts.cancel then opts.cancel() end
      return true -- never to the screen behind
    end
    return false
  end
end

return B
