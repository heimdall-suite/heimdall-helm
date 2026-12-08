-- Helm settings, X9D: bytes, chunks, links, requests (#76). Run by
-- ../helm.lua with the shared table.
local H = ...
local band, rshift = bit32.band, bit32.rshift

local P = { INFO = 0x01, META = 0x02, GET = 0x03, SET = 0x04, SAVE = 0x05, REVERT = 0x06 }

local VERSION = 1
local TIMEOUT = 200 -- 10 ms ticks, from the last chunk heard
local RETRIES = 5

function P.u16(v) return { band(v, 0xFF), band(rshift(v, 8), 0xFF) } end
function P.u32(v)
  return { band(v, 0xFF), band(rshift(v, 8), 0xFF), band(rshift(v, 16), 0xFF), band(rshift(v, 24), 0xFF) }
end

local function cat(a, b)
  local out = {}
  for i = 1, #a do out[#out + 1] = a[i] end
  for i = 1, #b do out[#out + 1] = b[i] end
  return out
end
P.cat = cat

local Reader = {}
Reader.__index = Reader
function Reader:u8() local v = self.m[self.p] or 0; self.p = self.p + 1; return v end
function Reader:u16() return self:u8() + self:u8() * 256 end
function Reader:u32() return self:u16() + self:u16() * 65536 end
-- 8 characters at a time: one at a time leaves a new string per byte for
-- the garbage collector, about 10 KB for a 140-byte choice list.
function Reader:str()
  local n, s, m = self:u8(), "", self.m
  local p = self.p
  local e = p + n - 1
  while p + 7 <= e do
    s = s .. string.char(m[p], m[p + 1], m[p + 2], m[p + 3], m[p + 4], m[p + 5], m[p + 6], m[p + 7])
    p = p + 8
  end
  while p <= e do
    s = s .. string.char(m[p])
    p = p + 1
  end
  self.p = e + 1
  return s
end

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
  if H.link == "crsf" then
    return crossfireTelemetryPush(0x7A, cat({ 0xC8, 0xEA }, c))
  end
  for i = #c + 1, 6 do c[i] = 0 end
  return sportTelemetryPush(0x0D, 0x60, c[1] + c[2] * 256, c[3] + c[4] * 256 + c[5] * 65536 + c[6] * 16777216)
end

-- The next chunk received, or nil.
local function pop_chunk()
  if H.link == "crsf" then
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
      return cat(P.u16(app), P.u32(value))
    end
    phys, prim, app, value = sportTelemetryPop()
  end
  return nil
end

local reqId = 0
local cur -- the request in flight
local rx  -- the reply being put together

-- One request at a time. onOk(reader) on status ok, onErr(status) on
-- any other status, onErr(nil) when no reply came after the retries.
function P.request(typ, body, onOk, onErr)
  reqId = (reqId + 1) % 256
  cur = {
    typ = typ, ok = onOk, err = onErr, next = 1, heard = getTime(), tries = 1,
    chunks = chunks(cat({ VERSION, typ, reqId, #body }, body), H.link == "crsf" and 58 or 6),
  }
  rx = nil
end

function P.busy() return cur ~= nil end
function P.tries() return cur and cur.tries or 0 end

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

function P.poll()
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
        rx = nil
        if m[5] == 0 then
          done.ok(setmetatable({ m = m, p = 6 }, Reader)) -- after header + status
        else
          done.err(m[5])
        end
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

function P.status_text(s)
  if s == nil then return "no reply" end
  local names = { [0] = "ok", "out of range", "min/center/max order", "must be 0 or 1", "not a choice",
    "format", "no such port", "port in use", "unknown setting", "flash write failed", "busy, try again" }
  local proto = { [0x80] = "unknown request", [0x81] = "bad length", [0x82] = "not from the radio",
    [0x83] = "protocol version", [0x84] = "reply too big" }
  return names[s] or proto[s] or string.format("error 0x%02X", s)
end

return P
