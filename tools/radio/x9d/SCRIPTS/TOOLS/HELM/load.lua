-- Helm settings, X9D: Info, the settings list, the values (#76). Run by
-- ../helm.lua with the shared table, only while loading: the screens and
-- editing aren't in memory then.
--
-- The settings list is read once per firmware version and kept on the
-- SD card (cache.lua): 87 ParamMeta requests take about a minute over
-- S.Port. Each description goes straight to the file; memory keeps only
-- the groups, as setting ids.
local H = ...
local P, C = H.P, H.C
local band = bit32.band

local L = {}

local F_HIDDEN = 2
local GET_MAX = 62

local function fail(text)
  H.screen = "error"
  H.status = text
end

local function write(mode, line)
  local f = io.open(C.path(), mode)
  if f == nil then return end
  io.write(f, line, "\n")
  io.close(f)
end

-- Groups by the name's first part: out0.min and out0.fs under "out0".
local groups, byName
local function add(id, name, flags)
  if band(flags, F_HIDDEN) ~= 0 then return end
  local g = string.match(name, "^([^.]+)%.") or "general"
  local grp = byName[g]
  if grp == nil then
    grp = { name = g, ids = {} }
    byName[g] = grp
    groups[#groups + 1] = grp
  end
  grp.ids[#grp.ids + 1] = id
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
  H.groups = groups
  groups, byName = nil, nil
  H.progress = nil
  H.screen = "menu"
  H.sel, H.top = H.menuSel, 1
end

-- Asks Helm for every setting's description, and writes each straight
-- to the SD card. A list cut short has too few lines, so it isn't used.
local function load_meta(id)
  if id >= H.info.count then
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
    write("a", name .. "|" .. typ .. "|" .. kind .. "|" .. unit .. "|" .. flags .. "|" .. min .. "|" .. max
      .. "|" .. r:str())
    add(id, name, flags)
    collectgarbage()
    load_meta(id + 1)
  end, function(s) fail("Reading settings: " .. P.status_text(s)) end)
end

function L.start()
  H.screen = "load"
  H.status = "Asking Helm"
  H.progress = nil
  H.groups = nil
  H.meta = {}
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
    groups, byName = {}, {}
    if not H.noCache and C.read(function(id, p) add(id, p[1], tonumber(p[5])) end) then
      L.load_values(show_menu)
    else
      H.noCache = false
      groups, byName = {}, {}
      H.status = "Reading settings (once)"
      write("w", C.key())
      load_meta(0)
    end
  end, function(s) fail("Helm: " .. P.status_text(s)) end)
end

return L
