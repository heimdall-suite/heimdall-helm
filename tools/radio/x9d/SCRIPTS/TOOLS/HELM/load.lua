-- Helm settings, X9D: Info, the settings list, the values (#76). Run by
-- ../helm.lua with the shared table; dropped from memory between loads.
--
-- The settings list is read once per firmware version and kept on the
-- SD card (helm_<board>.dat): 87 ParamMeta requests take about a minute
-- over S.Port.
local H = ...
local P = H.P
local band = bit32.band

local L = {}

local F_HIDDEN = 2
local GET_MAX = 62

local function fail(text)
  H.screen = "error"
  H.status = text
end

local function cache_path()
  return "/SCRIPTS/TOOLS/HELM/helm_" .. string.gsub(H.info.board, "[^%w_%-]", "_") .. ".dat"
end

local function cache_key()
  return "v1|" .. H.info.fw .. "|" .. H.info.count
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

-- The settings list from the SD card, if it matches this firmware. Read
-- a line at a time: the whole file as one string costs more memory.
local function load_cache()
  local f = io.open(cache_path(), "r")
  if f == nil then return false end
  local list, id, rest, ok = {}, -1, "", true
  while ok do
    local s = io.read(f, 128)
    if s == nil or #s == 0 then break end
    rest = rest .. s
    while ok do
      local e = string.find(rest, "\n", 1, true)
      if e == nil then break end
      local line = string.sub(rest, 1, e - 1)
      rest = string.sub(rest, e + 1)
      if id < 0 then
        ok = line == cache_key()
      else
        local p = split(line)
        ok = #p == 8
        if ok then
          list[id] = { p[1], tonumber(p[2]), tonumber(p[3]), tonumber(p[4]), tonumber(p[5]),
            tonumber(p[6]), tonumber(p[7]), p[8] }
        end
      end
      id = id + 1
    end
  end
  io.close(f)
  if not ok or id ~= H.info.count then return false end
  H.meta = list
  return true
end

local function save_cache()
  local f = io.open(cache_path(), "w")
  if f == nil then return end
  io.write(f, cache_key(), "\n")
  for id = 0, H.info.count - 1 do
    local m = H.meta[id]
    io.write(f, m[1], "|", m[2], "|", m[3], "|", m[4], "|", m[5], "|", m[6], "|", m[7], "|", m[8], "\n")
  end
  io.close(f)
end

-- Groups by the name's first part: out0.min and out0.fs under "out0".
local function build_groups()
  local groups, byName = {}, {}
  for id = 0, H.info.count - 1 do
    local name = H.meta[id][1]
    if band(H.meta[id][5], F_HIDDEN) == 0 then
      local dot = string.find(name, ".", 1, true)
      local g = dot and string.sub(name, 1, dot - 1) or "general"
      local grp = byName[g]
      if grp == nil then
        grp = { name = g, rows = {} }
        byName[g] = grp
        groups[#groups + 1] = grp
      end
      grp.rows[#grp.rows + 1] = { id = id, label = dot and string.sub(name, dot + 1) or name }
    end
  end
  H.groups = groups
end

-- Every value, then done(). A lost chunk costs the whole reply, so S.Port
-- (6-byte chunks) reads 16 values at a time, about 14 chunks, not 62.
function L.load_values(done)
  local first = 0
  local block = H.link == "crsf" and GET_MAX or 16
  local function next_block()
    local n = math.min(block, H.info.count - first)
    P.request(P.GET, P.cat(P.u16(first), { n }), function(r)
      r:u16()
      local got = r:u8()
      for i = 0, got - 1 do H.vals[first + i] = r:u32() end
      first = first + got
      H.progress = { first, H.info.count }
      if first < H.info.count then next_block() else done() end
    end, function(s) fail("Reading values: " .. P.status_text(s)) end)
  end
  H.status = "Reading values"
  H.progress = { 0, H.info.count }
  next_block()
end

local function show_menu()
  H.progress = nil
  H.screen = "menu"
  H.sel, H.top = H.menuSel, 1
end

local function load_meta(id)
  if id >= H.info.count then
    save_cache()
    build_groups()
    L.load_values(show_menu)
    return
  end
  H.progress = { id, H.info.count }
  P.request(P.META, P.u16(id), function(r)
    r:u16()
    local typ, kind, unit, flags = r:u8(), r:u8(), r:u8(), r:u8()
    local min, max = r:u32(), r:u32()
    r:u32() -- default
    local name = r:str()
    H.meta[id] = { name, typ, kind, unit, flags, min, max, r:str() }
    load_meta(id + 1)
  end, function(s) fail("Reading settings: " .. P.status_text(s)) end)
end

function L.start()
  H.screen = "load"
  H.status = "Asking Helm"
  H.progress = nil
  P.request(P.INFO, {}, function(r)
    local ver = r:u8()
    r:u8() -- capabilities: none used yet
    local flags = r:u8()
    local info = { count = r:u16() }
    r:u8() -- max message length
    info.uart, info.i2c = r:u16(), r:u16()
    info.board, info.fw = r:str(), r:str()
    H.info = info
    if ver ~= 1 then
      fail("Helm speaks v" .. ver .. ", this script v1")
      return
    end
    H.unsaved = band(flags, 1) ~= 0
    if not H.noCache and load_cache() then
      build_groups()
      L.load_values(show_menu)
    else
      H.noCache = false
      H.status = "Reading settings (once)"
      H.meta = {}
      load_meta(0)
    end
  end, function(s) fail("Helm: " .. P.status_text(s)) end)
end

return L
