-- Helm settings, GX15: Info, the settings list, the values (#76). Run by
-- ../helm.lua with the shared table.
--
-- The settings list is read once per firmware version and kept on the
-- SD card, HELM/helm_<board>.dat: a key line (format, firmware, count),
-- then one line per setting, name|type|kind|unit|flags|min|max|choices.
-- 87 ParamMeta requests take about 20 s over ExpressLRS. The GX15 has
-- the memory to keep the whole list loaded.
local H = ...
local P = H.P
local band = bit32.band

local A = {}

local F_HIDDEN = 2
local GET_MAX = 62

local function fail(text)
  H.screen = "error"
  H.status = text
end

local function path()
  return "/SCRIPTS/TOOLS/HELM/helm_" .. string.gsub(H.info.board, "[^%w_%-]", "_") .. ".dat"
end

local function key()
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

local function meta(name, typ, kind, unit, flags, min, max, choices)
  return { name = name, type = typ, kind = kind, unit = unit, flags = flags, min = min, max = max,
    choices = choices }
end

-- The list from the SD card into H.meta; false if there's none, or it's
-- for another firmware.
local function read_list()
  local f = io.open(path(), "r")
  if f == nil then return false end
  local text = ""
  while true do
    local s = io.read(f, 512)
    if s == nil or #s == 0 then break end
    text = text .. s
  end
  io.close(f)
  local list, id = {}, -1
  for line in string.gmatch(text, "([^\n]*)\n") do
    if id < 0 then
      if line ~= key() then return false end
    else
      local p = split(line)
      if #p ~= 8 then return false end
      list[id] = meta(p[1], tonumber(p[2]), tonumber(p[3]), tonumber(p[4]), tonumber(p[5]),
        tonumber(p[6]), tonumber(p[7]), p[8])
    end
    id = id + 1
  end
  if id ~= H.info.count then return false end
  H.meta = list
  return true
end

-- Written in one go once the whole list is in, so a list cut short is
-- never on the card.
local function write_list()
  local f = io.open(path(), "w")
  if f == nil then return end
  io.write(f, key(), "\n")
  for id = 0, H.info.count - 1 do
    local m = H.meta[id]
    io.write(f, m.name, "|", m.type, "|", m.kind, "|", m.unit, "|", m.flags, "|", m.min, "|", m.max, "|",
      m.choices, "\n")
  end
  io.close(f)
end

-- Groups by the name's first part: out0.min and out0.fs under "out0";
-- names without a dot under "general". Hidden settings are left out.
local function make_groups()
  local groups, byName = {}, {}
  for id = 0, H.info.count - 1 do
    local m = H.meta[id]
    if band(m.flags, F_HIDDEN) == 0 then
      local g = string.match(m.name, "^([^.]+)%.") or "general"
      local grp = byName[g]
      if grp == nil then
        grp = { name = g, ids = {} }
        byName[g] = grp
        groups[#groups + 1] = grp
      end
      grp.ids[#grp.ids + 1] = id
    end
  end
  H.groups = groups
end

-- Every value into H.vals, then done().
function A.load_values(done)
  local first = 0
  local function next_block()
    local n = math.min(GET_MAX, H.info.count - first)
    P.request(P.GET, P.cat(P.u16(first), { n }), function(r)
      r:u16()
      local got = r:u8()
      for i = 0, got - 1 do H.vals[first + i] = r:u32() end
      first = first + got
      H.progress = { first, H.info.count }
      if first < H.info.count then next_block() else done() end
    end, function(s) fail("Reading values: " .. P.status_text(s)) end)
  end
  H.screen = "load"
  H.status = "Reading values"
  H.progress = { 0, H.info.count }
  next_block()
end

local function show_menu()
  H.progress = nil
  H.screen = "menu"
  H.sel, H.top = H.menuSel, 1
end

-- Asks Helm for every setting's description.
local function load_meta(id)
  if id >= H.info.count then
    write_list()
    make_groups()
    A.load_values(show_menu)
    return
  end
  H.progress = { id, H.info.count }
  P.request(P.META, P.u16(id), function(r)
    r:u16()
    local typ, kind, unit, flags = r:u8(), r:u8(), r:u8(), r:u8()
    local min, max = r:u32(), r:u32()
    r:u32() -- default
    local name = r:str()
    H.meta[id] = meta(name, typ, kind, unit, flags, min, max, r:str())
    load_meta(id + 1)
  end, function(s) fail("Reading settings: " .. P.status_text(s)) end)
end

function A.start()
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
    if not H.noCache and read_list() then
      make_groups()
      A.load_values(show_menu)
    else
      H.noCache = false
      H.meta = {}
      H.status = "Reading settings (once per firmware)"
      load_meta(0)
    end
  end, function(s) fail("Helm: " .. P.status_text(s)) end)
end

return A
