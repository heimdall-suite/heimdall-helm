-- Helm settings, X9D: the settings list on the SD card (#76). Run by
-- ../helm.lua with the shared table; small, so it stays loaded.
--
-- HELM/helm_<board>.dat: a key line (format, firmware, count), then one
-- line per setting: name|type|kind|unit|flags|min|max|choices. It's
-- never in memory as a whole: the X9D ran out holding it.
local H = ...

local C = {}

function C.path()
  return "/SCRIPTS/TOOLS/HELM/helm_" .. string.gsub(H.info.board, "[^%w_%-]", "_") .. ".dat"
end

function C.key()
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

-- Calls fn(id, fields) for every setting in the list, a line at a time.
-- False if there's no list, or it's for another firmware.
function C.read(fn)
  local f = io.open(C.path(), "r")
  if f == nil then return false end
  local id, rest, ok = -1, "", true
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
        ok = line == C.key()
      else
        local p = split(line)
        ok = #p == 8
        if ok then fn(id, p) end
      end
      id = id + 1
    end
  end
  io.close(f)
  return ok and id == H.info.count
end

-- The descriptions of one group's settings into H.meta:
-- [id] = { name, type, kind, unit, flags, min, max, choices }.
function C.open_group(grp)
  local want = {}
  for i = 1, #grp.ids do want[grp.ids[i]] = true end
  H.meta = {}
  collectgarbage()
  return C.read(function(id, p)
    if want[id] then
      H.meta[id] = { p[1], tonumber(p[2]), tonumber(p[3]), tonumber(p[4]), tonumber(p[5]),
        tonumber(p[6]), tonumber(p[7]), p[8] }
    end
  end)
end

return C
