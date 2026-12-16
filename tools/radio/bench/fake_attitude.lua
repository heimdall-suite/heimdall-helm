-- Fake CRSF attitude for heimdall-radio's workbench (#49): EdgeTX's Ptch
-- and Roll sensors, in radians as EdgeTX gives them, swaying slowly:
-- pitch +-6 degrees, roll +-20. For looking at the horizon widget.
local IDS = { Ptch = 9001, Roll = 9002 }
local real = { getFieldInfo = getFieldInfo, getValue = getValue }

function getFieldInfo(name)
  if IDS[name] then return { id = IDS[name], name = name } end
  return real.getFieldInfo(name)
end

function getValue(src)
  local t = getTime() / 100
  if src == IDS.Ptch or src == "Ptch" then return math.rad(6 * math.sin(t / 3)) end
  if src == IDS.Roll or src == "Roll" then return math.rad(20 * math.sin(t / 4.7)) end
  return real.getValue(src)
end
