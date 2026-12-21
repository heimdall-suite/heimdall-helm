-- Helm compass calibration from the radio (#180), RadioMaster GX15.
--
-- EdgeTX tool script, next to helm.lua: copy SCRIPTS/TOOLS/helmcal.lua
-- and the folder SCRIPTS/TOOLS/HELM/ (it uses HELM/blocks.lua and
-- HELM/proto.lua), then SYS > Tools > "Helm compass". Talks CRSF to the
-- receiver: RunAction and ActionStatus,
-- .docs/architecture/radio-config.md.
--
-- A step-by-step guide, the same as `mag calibrate` and `mag level` on
-- the CLI but with no USB cable, so it can be done with everything
-- mounted, outdoors:
--   1. turn the boat through every direction (hard and soft iron)
--   2. one slow level turn (the heading's centre, where it's used)
--   3. check the heading against a phone, then save or drop.
-- Each step shows how far it got, and the board says whether the fit is
-- good enough; nothing is kept over a reboot until "Save".
local toolName = "TNS|Helm compass|TNE"

local DIR = "/SCRIPTS/TOOLS/HELM/"

local H = {} -- what proto.lua and blocks.lua share
local P, B, k, L
local band, lshift = bit32.band, bit32.lshift

-- radio_cfg_actions.h's numbers.
local RUN_ACTION, ACTION_STATUS = 0x11, 0x12
local CAL_START, CAL_FINISH, CAL_CANCEL = 1, 2, 3
local LEVEL_START, LEVEL_FINISH, LEVEL_CANCEL = 4, 5, 6
local GROUP_MAG = 1
local ST_CAL, ST_CAL_OVER, ST_LEVEL, ST_LEVEL_OVER = 1, 2, 3, 4
local F_FOUND, F_CALIBRATED, F_HEADING, F_FITTED = 1, 2, 4, 8
local CAP_RUN_ACTION = 2
local RESULTS = { [0] = "done", "too few samples", "not turned enough",
  "field out of range: steel close by?", "poor fit: steel close by, or it moved",
  "busy, try again", "calibrate first" }

local POLL = 50 -- 10 ms ticks between status reads

local step = "wait" -- wait, error, none, intro, collect, fitted, level, failed, check, done
local why           -- the error screen's text, or why a finish failed
local st            -- the last status record
local fit           -- the calibration's fit when it finished: { radius, residual }
local queue         -- the next request once the link is free: { typ, body, ok, err }
local pending = false -- a button's request is queued or on its way
local lastPoll = 0
local unsaved = false -- Helm has changes not saved yet
local dialog
local failed        -- why the board didn't take a step: { title, lines, buttons }

---------------------------------------------------------------- requests

-- One request at a time; the status reads give way to this. A button
-- pressed before the last one is answered does nothing: a double tap
-- mustn't run an action twice.
local function send(typ, body, ok)
  if pending then
    k:toast("Wait, still sending", "warn")
    return
  end
  pending = true
  queue = { typ, body, function(r)
    pending = false
    ok(r)
  end, function(s)
    pending = false
    k:toast(P.status_text(s), "warn")
  end }
end

local function read_status(r)
  r:u8() -- group
  return { state = r:u8(), flags = r:u8(), total = r:u16(), heading = r:u16(), samples = r:u16(),
    rejected = r:u16(), coverage = r:u8(), cells = r:u32(), radius = r:u16(), residual = r:u16(),
    vertical = r:u16() }
end

local function poll()
  lastPoll = getTime()
  P.request(ACTION_STATUS, { GROUP_MAG }, function(r) st = read_status(r) end, function() end)
end

-- Runs an action; then(result) once the board has answered.
local function action(a, after)
  send(RUN_ACTION, { a }, function(r) after(r:u8()) end)
end

local function start()
  step = "load"
  P.request(P.INFO, {}, function(r)
    local ver, caps, flags = r:u8(), r:u8(), r:u8()
    unsaved = band(flags, 1) ~= 0
    if ver ~= 1 then
      step, why = "error", "Helm speaks v" .. ver .. ", this script v1"
    elseif band(caps, CAP_RUN_ACTION) == 0 then
      step = "none"
    else
      step = "intro"
      poll()
    end
  end, function(s)
    step, why = "error", "Helm: " .. P.status_text(s)
  end)
end

---------------------------------------------------------------- drawing

local function tenths(v) return string.format("%d.%d", math.floor(v / 10), v % 10) end

local function has(flag) return st ~= nil and band(st.flags, flag) ~= 0 end

-- Lines of text on a card at the top of r ({ s } is dimmed); returns
-- the card's inside below them.
local function message(r, lines)
  local t = k.t
  local inner = k:card(r)
  local lh = k:lineH(t.font) + 6
  for i, s in ipairs(lines) do
    local o
    if type(s) == "table" then s, o = s[1], { color = t.dim } end
    k:text({ x = inner.x, y = inner.y + (i - 1) * lh, w = inner.w, h = lh }, s, o)
  end
  return { x = inner.x, y = inner.y + #lines * lh, w = inner.w, h = inner.h - #lines * lh }
end

-- n cells in a row, the ones in mask filled; groups of `per` apart.
local function cells(r, mask, n, per, labels)
  local t = k.t
  local groups = math.floor(n / per)
  local gw = math.floor((r.w - (groups - 1) * t.gap) / groups)
  for g = 0, groups - 1 do
    local gx = r.x + g * (gw + t.gap)
    local top = r.y
    if labels then
      k:text({ x = gx, y = r.y, w = gw, h = 18 }, labels[g + 1], { font = SMLSIZE or 0, color = t.dim, align = "center", pad = 0 })
      top = r.y + 18
    end
    local cw = math.floor(gw / per)
    for i = 0, per - 1 do
      local bit = g * per + i
      local c = { x = gx + i * cw, y = top, w = cw - 2, h = r.y + r.h - top }
      if band(mask, lshift(1, bit)) ~= 0 then
        lcd.drawFilledRectangle(c.x, c.y, c.w, c.h, t.sel)
      else
        lcd.drawRectangle(c.x, c.y, c.w, c.h, t.border)
      end
    end
  end
end

-- Buttons across r: { { label, fn, checked } ... }.
local function buttons(r, list)
  local spec = {}
  for i = 1, #list do spec[i] = "*" end
  for i, c in ipairs(L.cols(r, spec)) do
    k:button(c, list[i][1], { on = list[i][2], checked = list[i][3] })
  end
end

local function leave() H.leave = true end

local function close(fn)
  return function()
    dialog = nil
    if fn then fn() end
  end
end

local function save(after)
  send(P.SAVE, {}, function()
    unsaved = false
    if after then after() end
  end)
end

local function drop(after)
  send(P.REVERT, {}, function()
    unsaved = false
    if after then after() end
  end)
end

-- EXIT or "<": stop what's running, and don't lose changes unasked.
local function back()
  if step == "collect" or step == "level" then -- running, or timed out with what it has
    dialog = { { "Stop here?", "What's turned so far is lost." }, {
      { "Stop", close(function()
        action(step == "collect" and CAL_CANCEL or LEVEL_CANCEL, function() step = "intro" end)
      end) },
      { "Go on", close() } } }
  elseif unsaved then
    dialog = { { "The calibration isn't saved.", "It's lost at a reboot." }, {
      { "Save, leave", close(function() save(leave) end) },
      { "Drop, leave", close(function() drop(leave) end) },
      { "Stay", close() } } }
  else
    leave()
  end
end

local function compass_line()
  if st == nil then return "Compass: asking..." end
  if not has(F_FOUND) then return "Compass: not found. Is it plugged in?" end
  local s = "Compass: " .. tenths(st.total) .. " uT"
  if has(F_HEADING) then s = s .. ", heading " .. math.floor(st.heading / 10) end
  return s .. (has(F_CALIBRATED) and ", calibrated" or ", not calibrated")
end

local function start_cal()
  why = nil
  action(CAL_START, function()
    st = nil
    step = "collect"
  end)
end

local function start_level()
  why = nil
  action(LEVEL_START, function(res)
    if res == 0 then
      st = nil
      step = "level"
    else
      why = RESULTS[res] or ("result " .. res)
    end
  end)
end

-- Why the board refused a finish, in words for what to do about it.
-- seen: the last status before Finish, to tell apart what "poor fit"
-- was (the level turn's three checks share it).
local function refused(res, seen, isLevel)
  if res == 1 then return { "Too few samples.", "Turn it more slowly." } end
  if res == 2 then
    if isLevel then return { "Not all the way round yet:", "turn until all 12 boxes are filled." } end
    return { "Not every direction yet:", "75 % of the sectors are needed." }
  end
  if res == 3 then return { "The field is out of range:", "steel or a magnet close by?" } end
  if res == 4 and seen then
    if isLevel and seen.vertical > 15 then
      return { "It tilted while turning: off level by " .. tenths(seen.vertical) .. " uT,", "1.5 at most. Keep it flat, turn it slower." }
    end
    if seen.residual > 50 then
      return { "Not a clean fit (" .. tenths(seen.residual) .. " %): steel close by,", "or it was set down near some." }
    end
    if isLevel then return { "Too far off the calibration:", "calibrate again here, then the level turn." } end
  end
  return { RESULTS[res] or ("result " .. res) }
end

local function fail(title, lines, again, other)
  failed = { title = title, lines = lines, buttons = { again, other } }
  step = "failed"
end

---------------------------------------------------------------- steps

local function intro(body, foot)
  local lines = {
    "Two parts, outdoors or 30-50 cm off the floor,",
    "away from steel, cars and the phone:",
    "1. turn the boat slowly through every direction",
    "2. then turn it level, one slow full turn.",
    { unsaved and "Helm has unsaved changes: Save keeps them too." or "Nothing is kept until you save." },
    compass_line(),
  }
  if why then lines[#lines + 1] = why end
  message(body, lines)
  local list = {}
  if has(F_FOUND) then list[#list + 1] = { "Start", start_cal, true } end
  if has(F_CALIBRATED) then list[#list + 1] = { "Level turn only", start_level } end
  list[#list + 1] = { "Leave", back }
  buttons(foot, list)
end

local FACES = { "+X", "-X", "+Y", "-Y", "+Z", "-Z" }

local function collect(body, foot)
  local t = k.t
  local s = st or { state = ST_CAL, coverage = 0, cells = 0, samples = 0, rejected = 0, flags = 0 }
  local lines = {
    "Slowly: nose up, nose down, each side down,",
    "upside down, and the turns in between.",
  }
  local rest = message(body, lines)
  local rows = L.rows(rest, { 28, 44, "*" }, t.gap)
  k:bar(rows[1], s.coverage, 0, 100, { label = "Sectors", value = s.coverage .. " %, 75 needed" })
  cells(rows[2], s.cells, 24, 4, FACES)
  local info = "Samples " .. s.samples .. ", outliers " .. s.rejected
  if has(F_FITTED) then info = info .. ", field " .. tenths(s.radius) .. " uT, fit " .. tenths(s.residual) .. " %" end
  if s.state == ST_CAL_OVER then info = "Time's up: Finish, or Stop and start over." end
  k:text(rows[3], why or info, { color = why and t.warn or nil })
  buttons(foot, {
    { "Finish", function()
      local seen = st
      action(CAL_FINISH, function(res)
        if res == 0 then
          fit = seen and { radius = seen.radius, residual = seen.residual }
          unsaved = true
          why = nil
          step = "fitted"
        else
          fail("1/3 Not accepted", refused(res, seen, false), { "Start over", start_cal, true },
            { "Leave", function() step = "intro" end })
        end
      end)
    end, s.coverage >= 75 and has(F_FITTED) },
    { "Stop", back },
  })
end

local function fitted(body, foot)
  local lines = { "Calibrated." }
  if fit then
    lines[#lines + 1] = "Field " .. tenths(fit.radius) .. " uT (about 50 here), fit within " .. tenths(fit.residual) .. " %."
  end
  lines[#lines + 1] = ""
  lines[#lines + 1] = "Next: one slow level turn. It sets the heading's"
  lines[#lines + 1] = { "centre where it's used, with the boat level." }
  if why then lines[#lines + 1] = why end
  message(body, lines)
  buttons(foot, { { "Level turn", start_level, true }, { "Skip", function() step = "check" end } })
end

local function level(body, foot)
  local t = k.t
  local s = st or { state = ST_LEVEL, coverage = 0, cells = 0, vertical = 0, flags = 0 }
  local rest = message(body, {
    "Keep it level and turn it slowly all the way",
    "round, twice: about 10 s a turn.",
  })
  local rows = L.rows(rest, { 28, 30, "*" }, t.gap)
  k:bar(rows[1], s.coverage, 0, 100, { label = "Turned", value = s.coverage .. " %" })
  cells(rows[2], s.cells, 12, 12)
  local info = "Off level " .. tenths(s.vertical) .. " uT (1.5 most)"
  if s.state == ST_LEVEL_OVER then info = "Time's up: Finish, or Stop." end
  k:text(rows[3], why or info, { color = why and t.warn or nil })
  buttons(foot, {
    { "Finish", function()
      local seen = st
      action(LEVEL_FINISH, function(res)
        if res == 0 then
          unsaved = true
          why = nil
          step = "check"
        else
          fail("2/3 Not accepted", refused(res, seen, true), { "Turn again", start_level, true },
            { "Skip", function() step = "check" end })
        end
      end)
    end, s.coverage >= 100 and has(F_FITTED) },
    { "Stop", back },
  })
end

local function check(body, foot)
  local t = k.t
  local parts = L.rows(body, { "*", 84 }, t.gap)
  message(parts[1], {
    "Point the bow north, east, south and west and",
    "compare with a phone compass, a few steps away.",
  })
  local heading = has(F_HEADING) and tostring(math.floor(st.heading / 10)) or "---"
  k:tile(L.center(parts[2], 200, 84), "Heading", heading, { unit = "deg" })
  buttons(foot, {
    { "Save", function() save(function() step = "done"; why = "Saved: it stays over a reboot." end) end, true },
    { "Drop", function() drop(function() step = "done"; why = "Dropped: the old calibration is back." end) end },
    { "Again", start_cal },
  })
end

local function failed_step(body, foot)
  local t = k.t
  local lines = { "The board didn't take it:" }
  for _, s in ipairs(failed.lines) do lines[#lines + 1] = s end
  lines[#lines + 1] = { "Nothing changed from this try." }
  local rest = message(body, lines)
  lcd.drawFilledRectangle(rest.x - t.pad, body.y + 1, 4, body.h - 2, t.warn)
  buttons(foot, failed.buttons)
end

local function done(body, foot)
  message(body, { why or "" })
  buttons(foot, { { "Leave", leave, true } })
end

local TITLES = { intro = "Helm compass", collect = "1/3 Every direction", fitted = "1/3 Calibrated",
  level = "2/3 Level turn", failed = "", check = "3/3 Check the heading", done = "Helm compass" }

local function draw()
  local t = k.t
  if not H.crsf then
    local body, foot = k:page("Helm compass", { back = leave })
    message(L.inset(body, t.gap), { "This script talks CRSF:", "turn on the internal ExpressLRS module." })
    k:footer(foot, "EXIT: leave")
    return
  end
  if step == "wait" or step == "load" or step == "error" or step == "none" then
    local body, foot = k:page("Helm compass", { back = leave, right = "CRSF" })
    local lines
    if step == "wait" then
      lines = { "No telemetry from the receiver.", "Is the boat on and bound?", "",
        { "Just came off USB? Restart the radio:" }, { "its telemetry downlink can stay off until then." } }
    elseif step == "load" then
      lines = { "Asking Helm" }
    elseif step == "none" then
      lines = { "This Helm can't calibrate a compass", "from the radio: no compass port,", "or older firmware." }
    else
      lines = { why }
    end
    message(L.inset(body, t.gap), lines)
    if step == "error" then
      buttons(foot, { { "Try again", function() step = "wait" end, true }, { "Leave", leave } })
    else
      k:footer(foot, "EXIT: leave", P.busy() and step == "load" and "Sending..." or nil)
    end
    return
  end
  local title = step == "failed" and failed.title or TITLES[step]
  local body = k:page(title .. (unsaved and " *" or ""), { back = back, right = "CRSF", foot = false })
  -- Buttons big enough to hit in a hurry, above the screen's edge.
  local parts = L.rows(L.inset(body, t.gap), { "*", 52 }, t.gap)
  local foot
  body, foot = parts[1], parts[2]
  if step == "intro" then intro(body, foot)
  elseif step == "collect" then collect(body, foot)
  elseif step == "fitted" then fitted(body, foot)
  elseif step == "level" then level(body, foot)
  elseif step == "failed" then failed_step(body, foot)
  elseif step == "check" then check(body, foot)
  else done(body, foot) end
end

---------------------------------------------------------------- the tool

local function use(name)
  local chunk, err = loadScript(DIR .. name .. ".lua")
  if chunk == nil then error(name .. ".lua: " .. tostring(err)) end
  return chunk(H)
end

local function init()
  H.crsf = crossfireTelemetryPush ~= nil and crossfireTelemetryPush() == true
  B = use("blocks")
  L = B.layout
  k = B.new()
  P = use("proto")
end

-- The steps that read the compass's status as they go.
local LIVE = { intro = true, collect = true, level = true, check = true }

local function run(event, touch)
  k:frame(event, touch)
  draw()
  if dialog then k:dialog(dialog[1], dialog[2], { cancel = close() }) end
  k:done()
  if H.leave then return 1 end
  if H.crsf then
    if step == "wait" and getRSSI() > 0 then start() end
    if not P.busy() then
      if queue then
        local q = queue
        queue = nil
        P.request(q[1], q[2], q[3], q[4])
      elseif LIVE[step] and getTime() - lastPoll >= POLL then
        poll()
      end
    end
    P.poll()
  end
  return 0
end

return { init = init, run = run }
