-- Helm attitude widget (#49): an artificial horizon from the CRSF
-- attitude telemetry, EdgeTX's Ptch and Roll sensors. Colour radios
-- (GX15), any zone size; bigger zones get a pitch ladder.
--
-- Install: copy WIDGETS/HelmHzn/ to the SD card, discover sensors once
-- (MODEL > Telemetry > Discover) so Ptch and Roll exist, then add the
-- widget to a screen. Ptch and Roll can stay in radians (EdgeTX's
-- default) or be set to degrees. Helm sends attitude only while the estimate is
-- good (status OK or UNCALIBRATED), ten times a second.
--
-- Signs, as Helm's: pitch + is bow up, roll + is right side down. So bow
-- up moves the horizon down, right side down tilts it up on the right.
-- The view is from behind the boat, looking forward.
--
-- Plain lcd.* drawing, no heimdall-radio blocks: a horizon is its own
-- thing, and a widget can't share the tool script's copy.

local RANGE = 15        -- degrees of pitch from the middle to the top edge
-- 10 ms ticks without a new value: shown as stale. EdgeTX keeps the last
-- value when Helm stops sending; a board lying still can repeat one for
-- a while too, so this is long.
local STALE = 300
local LOOKUP = 200      -- retry finding the sensors this often

local DEG = 180 / math.pi

-- A sensor's id and its factor to degrees. EdgeTX gives Ptch and Roll
-- in radians, but the unit can be changed to degrees on the telemetry
-- page; getValue then gives degrees. Anything else is taken as radians.
local function sensor(name)
  local f = getFieldInfo(name)
  if f == nil then return nil, nil end
  if UNIT_DEGREE ~= nil and f.unit == UNIT_DEGREE then return f.id, 1 end
  return f.id, DEG
end

local function create(zone, options)
  return { zone = zone, options = options, at = -LOOKUP, last = 0 }
end

local function update(w, options) w.options = options end

-- The polygon p (a list of {x, y}) cut down to the side where
-- (x - hx) * nx + (y - hy) * ny >= 0 (Sutherland-Hodgman, one edge).
local function clip(p, hx, hy, nx, ny)
  local out = {}
  local n = #p
  for i = 1, n do
    local a, b = p[i], p[i % n + 1]
    local da = (a[1] - hx) * nx + (a[2] - hy) * ny
    local db = (b[1] - hx) * nx + (b[2] - hy) * ny
    if da >= 0 then out[#out + 1] = a end
    if (da >= 0) ~= (db >= 0) then
      local t = da / (da - db)
      out[#out + 1] = { a[1] + t * (b[1] - a[1]), a[2] + t * (b[2] - a[2]) }
    end
  end
  return out
end

local function fill(p, color)
  local r = math.floor
  for i = 2, #p - 1 do
    lcd.drawFilledTriangle(r(p[1][1] + 0.5), r(p[1][2] + 0.5), r(p[i][1] + 0.5), r(p[i][2] + 0.5),
      r(p[i + 1][1] + 0.5), r(p[i + 1][2] + 0.5), color)
  end
end

-- The segment cut to the zone (Liang-Barsky): nothing draws outside it.
local function line(z, x1, y1, x2, y2, color)
  local t0, t1 = 0, 1
  local dx, dy = x2 - x1, y2 - y1
  local edges = { { -dx, x1 - z.x }, { dx, z.x + z.w - 1 - x1 }, { -dy, y1 - z.y }, { dy, z.y + z.h - 1 - y1 } }
  for _, e in ipairs(edges) do
    local p, q = e[1], e[2]
    if p == 0 then
      if q < 0 then return end
    else
      local t = q / p
      if p < 0 then
        if t > t1 then return end
        if t > t0 then t0 = t end
      else
        if t < t0 then return end
        if t < t1 then t1 = t end
      end
    end
  end
  local f = math.floor
  lcd.drawLine(f(x1 + t0 * dx + 0.5), f(y1 + t0 * dy + 0.5), f(x1 + t1 * dx + 0.5), f(y1 + t1 * dy + 0.5),
    SOLID, color)
end

local function horizon(z, pitch, roll, dim)
  local sky = dim and lcd.RGB(90, 110, 130) or lcd.RGB(40, 120, 200)
  local ground = dim and lcd.RGB(110, 100, 90) or lcd.RGB(150, 95, 45)
  local white = dim and lcd.RGB(190, 190, 190) or WHITE
  local cx, cy = z.x + z.w / 2, z.y + z.h / 2
  local k = (z.h / 2) / RANGE -- pixels per degree
  local r = roll / DEG
  local ux, uy = math.cos(r), -math.sin(r) -- along the horizon
  local nx, ny = math.sin(r), math.cos(r)  -- towards the ground
  local hx, hy = cx + nx * pitch * k, cy + ny * pitch * k

  lcd.drawFilledRectangle(z.x, z.y, z.w, z.h, sky)
  local rect = { { z.x, z.y }, { z.x + z.w, z.y }, { z.x + z.w, z.y + z.h }, { z.x, z.y + z.h } }
  fill(clip(rect, hx, hy, nx, ny), ground)

  -- The horizon line; the ladder, every 5 degrees, on big zones.
  local L = z.w + z.h
  line(z, hx - ux * L, hy - uy * L, hx + ux * L, hy + uy * L, white)
  if z.h >= 120 then
    for d = -RANGE + 5, RANGE - 5, 5 do
      if d ~= 0 then
        local px, py = hx - nx * d * k, hy - ny * d * k
        local half = (d % 10 == 0) and z.w / 8 or z.w / 16
        line(z, px - ux * half, py - uy * half, px + ux * half, py + uy * half, white)
      end
    end
  end

  -- The boat: fixed in the middle.
  local yellow = lcd.RGB(255, 200, 0)
  local s = math.max(12, math.floor(z.w / 10))
  local x, y = math.floor(cx), math.floor(cy)
  lcd.drawFilledRectangle(x - 2 * s, y - 1, s, 3, yellow)
  lcd.drawFilledRectangle(x + s, y - 1, s, 3, yellow)
  lcd.drawFilledRectangle(x - 2, y - 2, 5, 5, yellow)
end

local function label(x, y, s, flags)
  lcd.drawText(x + 1, y + 1, s, flags + BLACK)
  lcd.drawText(x, y, s, flags + WHITE)
end

local function refresh(w, event, touch)
  local z = w.zone
  local now = getTime()
  if now - w.at >= LOOKUP then -- again and again: a unit can be changed
    w.pid, w.pk = sensor("Ptch")
    w.rid, w.rk = sensor("Roll")
    w.at = now
  end
  local small = z.h < 100 or z.w < 200
  local font = small and SMLSIZE or 0
  if w.pid == nil or w.rid == nil then
    lcd.drawFilledRectangle(z.x, z.y, z.w, z.h, lcd.RGB(60, 60, 60))
    label(z.x + 6, z.y + 6, "No Ptch/Roll sensors:", font)
    label(z.x + 6, z.y + 6 + (small and 16 or 24), "discover sensors", font)
    return
  end
  local p, r = getValue(w.pid), getValue(w.rid)
  if type(p) ~= "number" or type(r) ~= "number" then p, r = 0, 0 end
  if p ~= w.p or r ~= w.r then w.p, w.r, w.last = p, r, now end
  local pitch, roll = p * w.pk, r * w.rk
  local link = getRSSI() > 0
  local stale = not link or now - w.last > STALE

  horizon(z, pitch, roll, stale)

  local step = small and 14 or 22
  label(z.x + 4, z.y + 2, string.format("P %+.1f", pitch), font)
  label(z.x + 4, z.y + 2 + step, string.format("R %+.1f", roll), font)
  if stale then
    label(z.x + z.w - (small and 64 or 110), z.y + 2, link and "no attitude" or "no telemetry", font)
  end
end

return {
  name = "Horizon",
  options = {},
  create = create,
  update = update,
  refresh = refresh,
}
