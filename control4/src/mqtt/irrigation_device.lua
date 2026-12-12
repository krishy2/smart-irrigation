--- @module "mqtt.irrigation_device"
--- MQTT Irrigation, "Smart Irrigation device" mode: the device (our ESP32 or
--- Sonoff firmware) runs the schedules, sequences, weather adjustment and
--- safety. The driver parametrizes it and sends live commands, following the
--- smart-irrigation MQTT v1 spec (docs/MQTT.md in krishy2/smart-irrigation):
---
---   state   irrig/<id>/status|info|state|zone/<n>/state|sensors|weather (retained)
---   events  irrig/<id>/event
---   config  irrig/<id>/config/rev|zones|programs|program/<n>|system|location (retained)
---   result  irrig/<id>/config/result {req, ok, target, rev, error}
---   cmds    irrig/<id>/cmd/... (never retained)
---
--- Pure Lua: no Control4 calls.

local Device = {}
Device.__index = Device

Device.API = 1
Device.MAX_ZONES = 8
Device.MAX_PROGRAMS = 8
Device.MAX_STARTS = 6

local DAY_NAMES = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" }

local EVENT_NAMES = {
  zone_start = "Zone Started",
  zone_stop = "Zone Stopped",
  program_start = "Program Started",
  program_end = "Program Finished",
  skip = "Program Skipped",
  safety_stop = "Safety Stop",
}

local function trim(s)
  return (tostring(s or ""):gsub("^%s+", ""):gsub("%s+$", ""))
end

local function decode(payload)
  if type(payload) == "table" then
    return payload
  end
  if type(payload) ~= "string" or payload == "" then
    return nil
  end
  local ok, t = pcall(JSON.decode, JSON, payload)
  if ok then
    return t
  end
  return nil
end

local function isNull(v)
  return v == nil or (JSON and JSON.null ~= nil and v == JSON.null) or v == "null"
end

-----------------------------------------------------------------------
-- Settings <-> device objects (pure)
-----------------------------------------------------------------------

--- Start times: "05:30, sunrise, sunset-30, sunrise+15"
--- @return table[] starts device start objects
--- @return string|nil err
function Device.parseStarts(text)
  local out = {}
  for part in tostring(text or ""):gmatch("[^,;]+") do
    local p = trim(part):lower()
    if p ~= "" then
      local h, m = p:match("^(%d%d?):(%d%d)$")
      h, m = tonumber(h), tonumber(m)
      if h ~= nil then
        if h > 23 or m > 59 then
          return out, "bad time '" .. p .. "'"
        end
        out[#out + 1] = { type = "fixed", minute = h * 60 + m }
      else
        local kind, sign, off = p:match("^(sun%a+)%s*([%+%-]?)%s*(%d*)$")
        if (kind == "sunrise" or kind == "sunset") and (sign == "" or off ~= "") then
          local o = tonumber(off) or 0
          if sign == "-" then
            o = -o
          end
          out[#out + 1] = { type = kind, minute = o }
        else
          return out, "bad start '" .. p .. "' (use HH:MM, sunrise-30, sunset+15)"
        end
      end
      if #out > Device.MAX_STARTS then
        return out, "at most " .. Device.MAX_STARTS .. " start times"
      end
    end
  end
  return out
end

--- Device start objects -> the Start Times property text.
function Device.formatStarts(starts)
  local parts = {}
  for _, s in ipairs(type(starts) == "table" and starts or {}) do
    local m = tonumber(s.minute) or 0
    if s.type == "fixed" then
      parts[#parts + 1] = string.format("%02d:%02d", math.floor(m / 60), m % 60)
    elseif s.type == "sunrise" or s.type == "sunset" then
      if m == 0 then
        parts[#parts + 1] = s.type
      else
        parts[#parts + 1] = string.format("%s%s%d", s.type, m > 0 and "+" or "-", math.abs(m))
      end
    end
  end
  return table.concat(parts, ",")
end

--- Days: "Daily", "Odd", "Even", "Mon,Wed,Fri", "Every 2 days"
--- @param text string
--- @param today string|nil "YYYY-MM-DD", the anchor of an interval
--- @return table days device days object
--- @return string|nil err
function Device.parseDays(text, today)
  local t = trim(text):lower()
  if t == "" or t == "daily" or t == "every day" then
    return { mode = "weekdays", weekdays = { 0, 1, 2, 3, 4, 5, 6 } }
  end
  if t == "odd" or t == "even" then
    return { mode = t }
  end
  local n = tonumber(t:match("^every%s+(%d+)%s+days?$"))
  if n then
    return { mode = "interval", interval = n, anchor = today }
  end
  local list, seen = {}, {}
  for part in t:gmatch("[^,;%s]+") do
    local found = false
    for i, name in ipairs(DAY_NAMES) do
      if part:sub(1, 3) == name:lower() then
        found = true
        if not seen[i] then
          seen[i] = true
          list[#list + 1] = i - 1
        end
      end
    end
    if not found then
      return { mode = "weekdays", weekdays = { 0, 1, 2, 3, 4, 5, 6 } },
        "bad day '" .. part .. "' (use Mon,Tue,..., Daily, Odd, Even, Every N days)"
    end
  end
  table.sort(list)
  return { mode = "weekdays", weekdays = list }
end

--- Device days object -> the Days property text.
function Device.formatDays(days)
  if type(days) ~= "table" then
    return "Daily"
  end
  if days.mode == "odd" then
    return "Odd"
  elseif days.mode == "even" then
    return "Even"
  elseif days.mode == "interval" then
    return "Every " .. tostring(days.interval or 1) .. " days"
  end
  local wd = type(days.weekdays) == "table" and days.weekdays or {}
  if #wd == 7 then
    return "Daily"
  end
  local names = {}
  for _, d in ipairs(wd) do
    names[#names + 1] = DAY_NAMES[(tonumber(d) or 0) + 1]
  end
  return table.concat(names, ",")
end

--- Device steps -> the Zones property text ("1=10,2=7.5").
function Device.formatSteps(steps)
  local parts = {}
  for _, s in ipairs(type(steps) == "table" and steps or {}) do
    local mins = (tonumber(s.duration) or 0) / 60
    local txt = (mins == math.floor(mins)) and string.format("%d", mins) or string.format("%.1f", mins)
    parts[#parts + 1] = tostring(s.zone) .. "=" .. txt
  end
  return table.concat(parts, ",")
end

--- The program fields the driver owns, as a partial device program object.
--- Fields it does not send (season, monthly, per-step cycle/soak) keep the
--- device's values.
--- @param p table { name, enabled, startsText, daysText, steps = {zone, seconds}, weather, adjustMode, gap }
--- @param today string "YYYY-MM-DD"
--- @return table|nil payload
--- @return string|nil err
function Device.programPayload(p, today)
  local starts, errS = Device.parseStarts(p.startsText)
  if errS then
    return nil, errS
  end
  local days, errD = Device.parseDays(p.daysText, today)
  if errD then
    return nil, errD
  end
  local steps = {}
  for _, s in ipairs(p.steps or {}) do
    steps[#steps + 1] = { zone = s.zone, duration = s.seconds }
  end
  return {
    enabled = p.enabled and true or false,
    name = p.name,
    starts = starts,
    days = days,
    steps = steps,
    zone_delay = p.gap or 0,
    adjust = p.weather and (p.adjustMode or "percent") or "off",
  }
end

--- @param s table { maxRunMinutes, referenceEt0, maxPercent, rainSkipMm, freezeC }
function Device.systemPayload(s)
  local maxRun = math.floor((tonumber(s.maxRunMinutes) or 60) * 60)
  maxRun = math.max(60, math.min(14400, maxRun))
  local freeze = tonumber(s.freezeC)
  local dormancy = nil
  if s.dormancyMode ~= nil then
    local function clampNum(v, lo, hi, def)
      v = tonumber(v) or def
      return math.max(lo, math.min(hi, v))
    end
    dormancy = {
      mode = s.dormancyMode,
      tmax_c = clampNum(s.dormancyTmax, -10, 40, 15),
      et0_mm = clampNum(s.dormancyEt0, 0, 10, 1),
      margin_c = clampNum(s.dormancyMargin, 0, 15, 3),
      resume_days = math.floor(clampNum(s.dormancyResumeDays, 1, 30, 3)),
    }
    if tostring(s.dormancyFrom or ""):match("^%d%d%-%d%d$") then
      dormancy.from = s.dormancyFrom
    end
    if tostring(s.dormancyTo or ""):match("^%d%d%-%d%d$") then
      dormancy.to = s.dormancyTo
    end
  end
  return {
    dormancy = dormancy,
    max_zone_runtime = maxRun,
    et0_reference = tonumber(s.referenceEt0) or 5,
    max_adjust_pct = tonumber(s.maxPercent) or 150,
    skip = {
      rain_forecast_mm = tonumber(s.rainSkipMm) or 0,
      freeze = freeze ~= nil,
      freeze_c = freeze or 2,
    },
  }
end

--- @param l table { lat, lon, enabled }
function Device.locationPayload(l)
  local out = { weather_enabled = l.enabled and true or false }
  if tonumber(l.lat) and tonumber(l.lon) then
    out.lat = tonumber(l.lat)
    out.lon = tonumber(l.lon)
  end
  return out
end

-----------------------------------------------------------------------
-- Device link
-----------------------------------------------------------------------

--- @param opts table { publish(topic, payload), onEvent(name, data), onChange(self), log }
function Device.new(opts)
  local self = setmetatable({}, Device)
  opts = opts or {}
  self.publish = opts.publish or function() end
  self.onEvent = opts.onEvent or function() end
  self.onChange = opts.onChange or function() end
  self.log = opts.log
  self.base = ""
  self:reset()
  return self
end

function Device:reset()
  self.online = nil
  self.info = nil
  self.state = nil
  self.zones = {} -- [n] = { on, remaining }
  self.weather = nil
  self.sensors = nil
  self.config = { programs = {} }
  self.lastResult = nil
  self.reqSeq = 0
  self.pending = {} -- [req] = target
end

function Device:_log(level, fmt, ...)
  if self.log and self.log[level] then
    self.log[level](self.log, fmt, ...)
  end
end

--- @param base string "irrig/a1b2c3"
function Device:setBase(base)
  base = trim(base):gsub("/+$", "")
  if base ~= "" and not base:find("/", 1, true) then
    base = "irrig/" .. base -- just the id was typed
  end
  if base ~= self.base then
    self.base = base
    self:reset()
  end
end

function Device:topic(suffix)
  return self.base .. "/" .. suffix
end

--- Exact topics (the broker routes exact matches to child drivers).
function Device:subscriptions()
  if self.base == "" then
    return {}
  end
  local list = {}
  for _, s in ipairs({
    "status",
    "info",
    "state",
    "sensors",
    "weather",
    "event",
    "config/rev",
    "config/result",
    "config/zones",
    "config/programs",
    "config/system",
    "config/location",
  }) do
    list[#list + 1] = self:topic(s)
  end
  for n = 1, Device.MAX_ZONES do
    list[#list + 1] = self:topic("zone/" .. n .. "/state")
  end
  for n = 1, Device.MAX_PROGRAMS do
    list[#list + 1] = self:topic("config/program/" .. n)
  end
  return list
end

function Device:zoneCount()
  local n = self.info and tonumber(self.info.zones)
  if n == nil and type(self.config.zones) == "table" then
    n = #self.config.zones
  end
  return n
end

--- Send a command. payload is a table (JSON) or a string.
function Device:command(suffix, payload)
  if self.base == "" then
    return false
  end
  local body = type(payload) == "table" and JSON:encode(payload) or tostring(payload or "{}")
  self.publish(self:topic("cmd/" .. suffix), body)
  return true
end

--- Send a config change with a req id; the answer comes on config/result.
function Device:configure(target, payload)
  self.reqSeq = self.reqSeq + 1
  local req = "c4-" .. self.reqSeq
  payload.req = req
  self.pending[req] = target
  return self:command("config/" .. target, payload), req
end

-- Live commands -------------------------------------------------------

function Device:startZone(zone, seconds)
  return self:command("zone/" .. zone, { action = "on", duration = math.floor(seconds) })
end

function Device:stopZone(zone)
  return self:command("zone/" .. zone, { action = "off" })
end

function Device:stopAll()
  return self:command("stop_all", {})
end

function Device:skip()
  return self:command("skip", {})
end

function Device:runProgram(n, adjust)
  return self:command("program/" .. n, { action = "run", adjust = adjust ~= false })
end

function Device:setMode(mode)
  return self:command("mode", { mode = mode })
end

function Device:setRainDelayDays(days)
  days = math.max(0, math.min(30, math.floor(tonumber(days) or 0)))
  return self:command("rain_delay", { days = days })
end

function Device:setRainSensor(wet, ttl)
  return self:command("sensor/rain", { wet = wet and true or false, ttl = math.floor(tonumber(ttl) or 0) })
end

function Device:refreshWeather()
  return self:command("weather/refresh", {})
end

function Device:getConfig()
  return self:command("config/get", {})
end

-- Incoming ------------------------------------------------------------

--- @return boolean handled
function Device:onMessage(topic, payload)
  if self.base == "" or topic:sub(1, #self.base + 1) ~= self.base .. "/" then
    return false
  end
  local sub = topic:sub(#self.base + 2)
  if sub == "status" then
    local online = tostring(payload) == "online"
    if online ~= self.online then
      local was = self.online
      self.online = online
      if was ~= nil or online then
        self.onEvent(online and "Device Online" or "Device Offline", {})
      end
    end
  elseif sub == "info" then
    self.info = decode(payload)
    if type(self.info) == "table" and tonumber(self.info.api) and tonumber(self.info.api) > Device.API then
      self:_log("warn", "Device speaks MQTT API %s; this driver knows %d", tostring(self.info.api), Device.API)
    end
  elseif sub == "state" then
    self.state = decode(payload)
    if type(self.state) == "table" and type(self.state.zones) == "table" then
      for _, z in ipairs(self.state.zones) do
        if type(z) == "table" and tonumber(z.id) then
          self.zones[tonumber(z.id)] = { on = z.on == true, remaining = tonumber(z.remaining) or 0 }
        end
      end
    end
  elseif sub == "sensors" then
    self.sensors = decode(payload)
  elseif sub == "weather" then
    self.weather = decode(payload)
  elseif sub == "event" then
    local e = decode(payload)
    if type(e) == "table" then
      local name = EVENT_NAMES[e.type]
      if name then
        self.onEvent(name, { zone = tonumber(e.zone), program = e.program, reason = e.reason, source = e.source })
      end
    end
    return true
  elseif sub == "config/result" then
    local r = decode(payload)
    if type(r) == "table" then
      if r.req and self.pending[r.req] == nil then
        return true -- someone else's change
      end
      if r.req then
        self.pending[r.req] = nil
      end
      self.lastResult = r
      if r.ok then
        self:_log("info", "Device accepted %s (rev %s)", tostring(r.target), tostring(r.rev))
      else
        self:_log("warn", "Device rejected %s: %s", tostring(r.target), tostring(r.error))
      end
    end
  elseif sub == "config/rev" then
    self.config.rev = tonumber(payload)
  elseif sub == "config/zones" then
    self.config.zones = decode(payload)
  elseif sub == "config/programs" then
    self.config.programIds = decode(payload)
  elseif sub == "config/system" then
    self.config.system = decode(payload)
  elseif sub == "config/location" then
    self.config.location = decode(payload)
  else
    local n = tonumber(sub:match("^zone/(%d+)/state$"))
    if n then
      local z = decode(payload)
      if type(z) == "table" then
        self.zones[n] = { on = z.on == true, remaining = tonumber(z.remaining) or 0 }
      end
    else
      n = tonumber(sub:match("^config/program/(%d+)$"))
      if n == nil then
        return false
      end
      self.config.programs[n] = decode(payload) -- nil when deleted (empty message)
    end
  end
  self.onChange(self)
  return true
end

-- Views ---------------------------------------------------------------

function Device:activeZones()
  local out = {}
  for n = 1, Device.MAX_ZONES do
    if self.zones[n] and self.zones[n].on then
      out[#out + 1] = n
    end
  end
  return out
end

function Device:running()
  local r = type(self.state) == "table" and self.state.running or nil
  if type(r) ~= "table" or r.phase == "idle" or isNull(r.phase) then
    return nil
  end
  return r
end

function Device:isWatering()
  return self:running() ~= nil or #self:activeZones() > 0
end

function Device:remaining()
  local r = self:running()
  local left = r and tonumber(r.remaining) or 0
  for _, z in pairs(self.zones) do
    if z.on then
      left = math.max(left, z.remaining or 0)
    end
  end
  return left
end

function Device:programName(n)
  local p = self.config.programs[tonumber(n) or -1]
  if type(p) == "table" and p.name and p.name ~= "" then
    return p.name
  end
  return n and ("Program " .. tostring(n)) or nil
end

function Device:currentProgram()
  local r = self:running()
  if r and not isNull(r.program) and tonumber(r.program) then
    return self:programName(r.program)
  end
  return nil
end

function Device:rainDelayUntil()
  local s = self.state
  if type(s) == "table" and s.mode == "rain_delay" and not isNull(s.rain_delay_until) then
    return tostring(s.rain_delay_until)
  end
  return nil
end

function Device:weatherFactor()
  local w = self.weather
  return type(w) == "table" and tonumber(w.factor) or nil
end

--- Winter shutdown active (state.season.dormant), nil when unknown.
function Device:dormant()
  local s = self.state
  if type(s) == "table" and type(s.season) == "table" and not isNull(s.season.dormant) then
    return s.season.dormant == true
  end
  return nil
end

function Device:seasonText()
  local s = self.state
  if type(s) ~= "table" or type(s.season) ~= "table" then
    return ""
  end
  local se = s.season
  return string.format(
    "%s, 7-day high %s C, ET0 %s mm",
    se.dormant and "Winter shutdown" or "Active",
    tostring(se.tmax7 or "?"),
    tostring(se.et07 or "?")
  )
end

function Device:weatherSkip()
  local w = self.weather
  return type(w) == "table" and not isNull(w.skip) and w.skip ~= false and w.skip ~= nil
end

function Device:statusText()
  local r = self:running()
  if r == nil then
    local s = self.state
    if type(s) == "table" and s.mode == "off" then
      return "Off"
    end
    if type(s) == "table" and type(s.next_run) == "table" and s.next_run.at then
      return "Idle, next " .. tostring(s.next_run.at)
    end
    return "Idle"
  end
  local left = tonumber(r.remaining) or 0
  local text =
    string.format("%s zone %s, %d:%02d left", tostring(r.phase), tostring(r.zone), math.floor(left / 60), left % 60)
  local q = tonumber(r.queue_remaining) or 0
  if q > 0 then
    text = text .. string.format(", %d min queued", math.floor(q / 60))
  end
  return text
end

function Device:infoText()
  local i = self.info
  if type(i) ~= "table" then
    return ""
  end
  return string.format("%s fw %s, %s zones, %s", tostring(i.model), tostring(i.fw), tostring(i.zones), tostring(i.ip))
end

--- Driver properties from the device's config (for Import).
--- @return table props name -> value
function Device:importProperties()
  local props = {}
  local zones = self.config.zones
  if type(zones) == "table" then
    for i, z in ipairs(zones) do
      if i <= Device.MAX_ZONES and type(z) == "table" then
        props["Zone " .. i .. " Name"] = tostring(z.name or "")
      end
    end
  end
  for n = 1, 4 do
    local p = self.config.programs[n]
    local pre = "Program " .. n .. " "
    if type(p) == "table" then
      props[pre .. "Enabled"] = p.enabled and "Yes" or "No"
      props[pre .. "Name"] = tostring(p.name or ("Program " .. n))
      props[pre .. "Start Times"] = Device.formatStarts(p.starts)
      props[pre .. "Days"] = Device.formatDays(p.days)
      props[pre .. "Zones"] = Device.formatSteps(p.steps)
      props[pre .. "Weather Adjust"] = (p.adjust == "off") and "No" or "Yes"
    else
      props[pre .. "Enabled"] = "No"
      props[pre .. "Zones"] = ""
    end
  end
  local s = self.config.system
  if type(s) == "table" then
    if tonumber(s.max_zone_runtime) then
      props["Max Run Minutes"] = tostring(math.floor(tonumber(s.max_zone_runtime) / 60))
    end
    if tonumber(s.et0_reference) then
      props["Reference ET0 mm per day"] = tostring(s.et0_reference)
    end
    if tonumber(s.max_adjust_pct) then
      props["Max Adjustment Percent"] = tostring(s.max_adjust_pct)
    end
    if type(s.skip) == "table" then
      if tonumber(s.skip.rain_forecast_mm) then
        props["Rain Skip mm"] = tostring(s.skip.rain_forecast_mm)
      end
      props["Freeze Skip C"] = s.skip.freeze and tostring(s.skip.freeze_c or 2) or ""
    end
    local d = s.dormancy
    if type(d) == "table" then
      local modes = { off = "Off", climate = "Climate", dates = "Dates" }
      props["Winter Shutdown"] = modes[d.mode] or "Climate"
      for key, name in pairs({
        tmax_c = "Shutdown Max Temp C",
        et0_mm = "Shutdown ET0 mm",
        margin_c = "Shutdown Margin C",
        resume_days = "Shutdown Resume Days",
        from = "Shutdown From",
        to = "Shutdown To",
      }) do
        if d[key] ~= nil and not isNull(d[key]) then
          props[name] = tostring(d[key])
        end
      end
    end
  end
  local l = self.config.location
  if type(l) == "table" then
    props["Weather Enabled"] = l.weather_enabled and "Yes" or "No"
    if tonumber(l.lat) then
      props["Latitude"] = tostring(l.lat)
    end
    if tonumber(l.lon) then
      props["Longitude"] = tostring(l.lon)
    end
  end
  return props
end

return Device
