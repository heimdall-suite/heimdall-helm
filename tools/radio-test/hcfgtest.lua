-- Helm radio config protocol, bench test (#76). Not the settings
-- screen: it runs a fixed list of requests and shows what came back,
-- so the links can be checked on a real radio.
--
-- EdgeTX tool script: copy to /SCRIPTS/TOOLS/ on the radio's SD card,
-- then SYS (or Model) > Tools > "Helm cfg test". ENTER runs the list
-- again, EXIT leaves. Talks CRSF when the radio has a CRSF module,
-- S.Port otherwise. Every line is also appended to /LOGS/hcfgtest.txt.
-- Spec: .docs/architecture/radio-config.md.
local toolName = "TNS|Helm cfg test|TNE"

-- Setting ids this test uses (lib/params' ParamId).
local ID_TEST_COUNTER = 0
local ID_INPUT_PORT = 9 -- carries "not from the radio"
local ID_OUT0_SRC = 47 -- the longest choice string

local VERSION = 1
local INFO, META, GET, SET, SAVE, REVERT = 0x01, 0x02, 0x03, 0x04, 0x05, 0x06

local link -- "crsf" or "sport"
local lines = {}
local reqId = 0
local steps, stepIdx
local cur -- the request in flight
local rx -- the reply being put together
local testValue

local TIMEOUT = 200 -- 10 ms ticks: 2 s
local RETRIES = 3

-- Every line also goes to the SD card, so a run can be read on a PC.
local LOG_FILE = "/LOGS/hcfgtest.txt"

local function log(s)
  lines[#lines + 1] = s
  local f = io.open(LOG_FILE, "a")
  if f ~= nil then
    io.write(f, s, "\n")
    io.close(f)
  end
end

local function band(a, b) return bit32.band(a, b) end
local function rshift(a, n) return bit32.rshift(a, n) end

local function u16(v) return { band(v, 0xFF), band(rshift(v, 8), 0xFF) } end
local function u32(v)
  return { band(v, 0xFF), band(rshift(v, 8), 0xFF), band(rshift(v, 16), 0xFF), band(rshift(v, 24), 0xFF) }
end

local function cat(...)
  local out = {}
  for _, t in ipairs({ ... }) do
    for _, b in ipairs(t) do out[#out + 1] = b end
  end
  return out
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

local function send(type, body, onReply)
  reqId = (reqId + 1) % 256
  local msg = cat({ VERSION, type, reqId, #body }, body)
  cur = {
    type = type, onReply = onReply, chunks = chunks(msg, link == "crsf" and 58 or 6),
    next = 1, started = getTime(), sentAt = getTime(), tries = 1,
  }
  rx = nil
end

local function resend()
  log(string.format("  retry type %d after %dms", cur.type, (getTime() - cur.sentAt) * 10))
  cur.next = 1
  cur.sentAt = getTime()
  cur.tries = cur.tries + 1
  rx = nil
end

-- A whole reply in `rx.msg`: returns it, or nil while incomplete.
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

---------------------------------------------------------------- parsing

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

---------------------------------------------------------------- the test

local function ms(t) return (getTime() - t) * 10 end

local function status_text(s)
  local names = { [0] = "ok", "range", "order", "bool", "choice", "format", "port missing", "port claimed",
    "unknown", "flash write", "busy" }
  local proto = { [0x80] = "unknown type", [0x81] = "bad length", [0x82] = "not from radio",
    [0x83] = "bad version", [0x84] = "too big" }
  return names[s] or proto[s] or string.format("0x%02X", s)
end

local function build_steps()
  return {
    function() send(INFO, {}, function(r, m)
      local ver, caps, flags, count, maxLen = r:u8(), r:u8(), r:u8(), r:u16(), r:u8()
      local uart, i2c = r:u16(), r:u16()
      local board, fw = r:str(), r:str()
      log(string.format("Info %s %s %dB %dms", board, fw, #m, ms(cur.started)))
      log(string.format(" v%d n=%d max=%d unsaved=%d u=%X i=%X", ver, count, maxLen, band(flags, 1), uart, i2c))
    end) end,
    function() send(META, u16(ID_OUT0_SRC), function(r, m)
      local id, typ, kind, unit, flags = r:u16(), r:u8(), r:u8(), r:u8(), r:u8()
      r:u32(); r:u32(); r:u32()
      local name, choices = r:str(), r:str()
      log(string.format("Meta %s %dB %dms ch=%d", name, #m, ms(cur.started), #choices))
    end) end,
    function() send(GET, cat(u16(0), { 62 }), function(r, m)
      local first, count = r:u16(), r:u8()
      log(string.format("Get 62: %dB %dms n=%d", #m, ms(cur.started), count))
    end) end,
    function() send(GET, cat(u16(ID_TEST_COUNTER), { 1 }), function(r)
      r:u16(); r:u8()
      testValue = r:u32()
      log(string.format("test_counter = %d %dms", testValue, ms(cur.started)))
    end) end,
    function() send(SET, cat(u16(ID_TEST_COUNTER), u32(testValue + 1)), function(_, _, s)
      log(string.format("Set test_counter=%d: %s %dms", testValue + 1, status_text(s), ms(cur.started)))
    end) end,
    function() send(INFO, {}, function(r)
      r:u8(); r:u8()
      log("unsaved now " .. band(r:u8(), 1) .. " (want 1)")
    end) end,
    function() send(SET, cat(u16(ID_INPUT_PORT), u32(0)), function(_, _, s)
      log("Set input.port: " .. status_text(s) .. " (want not from radio)")
    end) end,
    function() send(REVERT, {}, function(_, _, s)
      log(string.format("Revert: %s %dms", status_text(s), ms(cur.started)))
    end) end,
    function() send(GET, cat(u16(ID_TEST_COUNTER), { 1 }), function(r)
      r:u16(); r:u8()
      log(string.format("test_counter = %d (want %d)", r:u32(), testValue))
    end) end,
    function() send(SAVE, {}, function(_, _, s)
      log(string.format("Save: %s %dms", status_text(s), ms(cur.started)))
    end) end,
  }
end

local function start()
  lines = {}
  local d = getDateTime()
  log(string.format("== %04d-%02d-%02d %02d:%02d:%02d", d.year, d.mon, d.day, d.hour, d.min, d.sec))
  log("Helm cfg test over " .. link)
  steps = build_steps()
  stepIdx = 1
  steps[1]()
end

local function init()
  if crossfireTelemetryPush ~= nil and crossfireTelemetryPush() then
    link = "crsf"
  else
    link = "sport"
  end
  start()
end

local function poll()
  if cur == nil then return end
  -- Send what's left of the request, one chunk per call.
  if cur.next <= #cur.chunks then
    if push_chunk(cur.chunks[cur.next]) then
      cur.next = cur.next + 1
    end
    return
  end
  local c = pop_chunk()
  while c ~= nil do
    -- The timeout runs from the last chunk heard, not from the request:
    -- a long reply over S.Port takes longer than TIMEOUT, and is still
    -- arriving.
    cur.sentAt = getTime()
    local m = take_reply(c)
    if m ~= nil then
      if m[2] == bit32.bor(cur.type, 0x80) and m[3] == reqId then
        local done = cur
        local s = m[5]
        if s == 0 then
          done.onReply(reader(m), m, s)
        elseif done.type == SET then
          done.onReply(nil, m, s)
        else
          log(string.format("type %d: %s", done.type, status_text(s)))
        end
        if done.tries > 1 then log("  (took " .. done.tries .. " tries)") end
        cur = nil
        stepIdx = stepIdx + 1
        if steps[stepIdx] ~= nil then
          steps[stepIdx]()
        else
          log("done")
        end
        return
      end
      rx = nil -- an old reply: ignore it
    end
    c = pop_chunk()
  end
  if getTime() - cur.sentAt > TIMEOUT then
    if cur.tries < RETRIES then
      resend()
    else
      log(string.format("type %d: no reply", cur.type))
      cur = nil
    end
  end
end

local function draw()
  lcd.clear()
  local h = (LCD_H ~= nil and LCD_H > 100) and 20 or 8
  local rows = math.floor((LCD_H or 64) / h)
  local first = math.max(1, #lines - rows + 1)
  for i = first, #lines do
    lcd.drawText(1, (i - first) * h, lines[i], SMLSIZE)
  end
end

local function run(event)
  if event == EVT_VIRTUAL_EXIT then
    return 1
  end
  if event == EVT_VIRTUAL_ENTER and cur == nil then
    start()
  end
  poll()
  draw()
  return 0
end

return { init = init, run = run }
