-- Tests for the MQTT Irrigation driver in "Smart Irrigation device" mode: the
-- device link (src/mqtt/irrigation_device.lua) and the driver glue. The
-- device side follows docs/MQTT.md (v1) in krishy2/smart-irrigation.
--
-- Run from the repo root:
--   make test

local T = require("testlib")
require("c4_shim")
require("lib.utils")
require("drivers-common-public.global.handlers")
require("drivers-common-public.global.lib")
require("drivers-common-public.global.timer")
JSON = JSON or require("JSON")
local Device = require("mqtt.irrigation_device")

-------------------------------------------------------------------------------
T.section("Settings <-> device objects")
-------------------------------------------------------------------------------
local starts, err = Device.parseStarts("05:30, sunrise, sunset-30, sunrise+15")
T.eq("no error", err, nil)
T.eq("starts", starts, {
  { type = "fixed", minute = 330 },
  { type = "sunrise", minute = 0 },
  { type = "sunset", minute = -30 },
  { type = "sunrise", minute = 15 },
})
T.eq("round trip", Device.formatStarts(starts), "05:30,sunrise,sunset-30,sunrise+15")
local _, badStart = Device.parseStarts("noon")
T.truthy("bad start reported", badStart)
local _, tooMany = Device.parseStarts("01:00,02:00,03:00,04:00,05:00,06:00,07:00")
T.truthy("more than 6 starts reported", tooMany)

T.eq("daily", Device.parseDays("Daily"), { mode = "weekdays", weekdays = { 0, 1, 2, 3, 4, 5, 6 } })
T.eq("weekdays, Sunday = 0", Device.parseDays("Fri,Mon,Sun"), { mode = "weekdays", weekdays = { 0, 1, 5 } })
T.eq(
  "interval",
  Device.parseDays("Every 3 days", "2026-12-12"),
  { mode = "interval", interval = 3, anchor = "2026-12-12" }
)
T.eq("odd", Device.parseDays("odd"), { mode = "odd" })
T.eq("format weekdays", Device.formatDays({ mode = "weekdays", weekdays = { 1, 3, 5 } }), "Mon,Wed,Fri")
T.eq("format all days", Device.formatDays({ mode = "weekdays", weekdays = { 0, 1, 2, 3, 4, 5, 6 } }), "Daily")
T.eq("format interval", Device.formatDays({ mode = "interval", interval = 2 }), "Every 2 days")
T.eq("format steps", Device.formatSteps({ { zone = 1, duration = 600 }, { zone = 3, duration = 90 } }), "1=10,3=1.5")

local payload = Device.programPayload({
  name = "Morning",
  enabled = true,
  startsText = "05:30",
  daysText = "Mon,Wed,Fri",
  steps = { { zone = 1, seconds = 600 }, { zone = 2, seconds = 300 } },
  weather = true,
  adjustMode = "water_balance",
  gap = 10,
}, "2026-12-12")
T.eq("program payload", payload, {
  enabled = true,
  name = "Morning",
  starts = { { type = "fixed", minute = 330 } },
  days = { mode = "weekdays", weekdays = { 1, 3, 5 } },
  steps = { { zone = 1, duration = 600 }, { zone = 2, duration = 300 } },
  zone_delay = 10,
  adjust = "water_balance",
})
local noWeather = Device.programPayload({ name = "x", startsText = "", daysText = "", steps = {}, weather = false })
T.eq("weather off -> adjust off", noWeather.adjust, "off")
local sys =
  Device.systemPayload({ maxRunMinutes = 60, referenceEt0 = 6, maxPercent = 200, rainSkipMm = 3, freezeC = 2 })
T.eq("system payload", sys, {
  max_zone_runtime = 3600,
  et0_reference = 6,
  max_adjust_pct = 200,
  skip = { rain_forecast_mm = 3, freeze = true, freeze_c = 2 },
})
local dorm = Device.systemPayload({
  dormancyMode = "climate",
  dormancyTmax = "50",
  dormancyEt0 = "1.0",
  dormancyMargin = "3",
  dormancyResumeDays = "3",
  dormancyFrom = "11-01",
  dormancyTo = "bad",
}).dormancy
T.eq("dormancy payload, clamped, bad date left out", dorm, {
  mode = "climate",
  tmax_c = 40,
  et0_mm = 1,
  margin_c = 3,
  resume_days = 3,
  from = "11-01",
})
T.eq("no dormancy unless asked", Device.systemPayload({}).dormancy, nil)
T.eq("max run capped at 4 h", Device.systemPayload({ maxRunMinutes = 1000 }).max_zone_runtime, 14400)
T.eq("freeze off when empty", Device.systemPayload({}).skip.freeze, false)
T.eq("location", Device.locationPayload({ lat = "32.88", lon = "13.19", enabled = true }), {
  weather_enabled = true,
  lat = 32.88,
  lon = 13.19,
})

-------------------------------------------------------------------------------
T.section("Device link")
-------------------------------------------------------------------------------
local pubs, evs = {}, {}
local d = Device.new({
  publish = function(t, p)
    pubs[#pubs + 1] = { topic = t, payload = p }
  end,
  onEvent = function(name, data)
    evs[#evs + 1] = name .. (data.zone and (":" .. data.zone) or "")
  end,
})
d:setBase("a1b2c3")
T.eq("a bare id gets the irrig/ prefix", d.base, "irrig/a1b2c3")
local subs = table.concat(d:subscriptions(), " ")
T.contains("subscribes to state", subs, "irrig/a1b2c3/state")
T.contains("subscribes to zone states", subs, "irrig/a1b2c3/zone/4/state")
T.contains("subscribes to program configs", subs, "irrig/a1b2c3/config/program/8")
T.contains("subscribes to config results", subs, "irrig/a1b2c3/config/result")

d:startZone(2, 300)
T.eq("zone on", pubs[#pubs].topic, "irrig/a1b2c3/cmd/zone/2")
T.eq("zone on payload", JSON:decode(pubs[#pubs].payload), { action = "on", duration = 300 })
d:runProgram(1, false)
T.eq("run program without weather", JSON:decode(pubs[#pubs].payload), { action = "run", adjust = false })
d:setRainDelayDays(45)
T.eq("rain delay capped at 30 days", JSON:decode(pubs[#pubs].payload), { days = 30 })
d:setRainSensor(true, 3600)
T.eq(
  "rain sensor",
  { pubs[#pubs].topic, JSON:decode(pubs[#pubs].payload).wet },
  { "irrig/a1b2c3/cmd/sensor/rain", true }
)
local _, req = d:configure("program/2", { enabled = false })
T.eq("config change topic", pubs[#pubs].topic, "irrig/a1b2c3/cmd/config/program/2")
T.eq("config change carries req", JSON:decode(pubs[#pubs].payload).req, req)

d:onMessage("irrig/a1b2c3/status", "online")
T.eq("online event", evs[#evs], "Device Online")
d:onMessage("irrig/a1b2c3/info", '{"model":"SONOFF-4CH","fw":"0.1.0","ip":"192.168.1.50","zones":4,"api":1}')
T.eq("zone count from info", d:zoneCount(), 4)
T.contains("info text", d:infoText(), "SONOFF-4CH fw 0.1.0")
d:onMessage(
  "irrig/a1b2c3/state",
  '{"mode":"auto","rain_delay_until":null,"running":{"phase":"run","zone":3,"program":1,"remaining":312,"queue_remaining":900},'
    .. '"zones":[{"id":3,"on":true,"remaining":312}],"next_run":{"at":"2026-12-13T05:30","program":1}}'
)
T.eq("watering", d:isWatering(), true)
T.eq("active zones", d:activeZones(), { 3 })
T.eq("remaining", d:remaining(), 312)
T.contains("status text", d:statusText(), "run zone 3, 5:12 left, 15 min queued")
d:onMessage("irrig/a1b2c3/config/program/1", '{"id":1,"name":"Morning","enabled":true}')
T.eq("program name from config", d:currentProgram(), "Morning")
d:onMessage("irrig/a1b2c3/zone/3/state", '{"id":3,"on":false,"remaining":0}')
d:onMessage("irrig/a1b2c3/state", '{"mode":"rain_delay","rain_delay_until":"2026-12-14","running":{"phase":"idle"}}')
T.eq("idle", d:isWatering(), false)
T.eq("rain delay", d:rainDelayUntil(), "2026-12-14")
d:onMessage(
  "irrig/a1b2c3/state",
  '{"mode":"auto","running":{"phase":"idle"},"season":{"dormant":true,"tmax7":11.2,"et07":0.8}}'
)
T.eq("winter shutdown", d:dormant(), true)
T.contains("season text", d:seasonText(), "Winter shutdown, 7-day high 11.2 C")
d:onMessage("irrig/a1b2c3/weather", '{"et0":4.1,"rain_fc":0.0,"factor":92,"skip":null}')
T.eq("weather factor", { d:weatherFactor(), d:weatherSkip() }, { 92, false })
d:onMessage("irrig/a1b2c3/event", '{"type":"zone_start","zone":2,"source":"schedule"}')
T.eq("zone_start -> Zone Started", evs[#evs], "Zone Started:2")
d:onMessage("irrig/a1b2c3/event", '{"type":"safety_stop","zone":2}')
T.eq("safety_stop -> Safety Stop", evs[#evs], "Safety Stop:2")
d:onMessage("irrig/a1b2c3/config/result", JSON:encode({ req = req, ok = false, target = "program/2", error = "bad" }))
T.eq("result for our change kept", d.lastResult.error, "bad")
d:onMessage("irrig/a1b2c3/config/result", '{"req":"web-1","ok":true,"target":"system"}')
T.eq("someone else's result ignored", d.lastResult.error, "bad")
d:onMessage("irrig/a1b2c3/config/program/1", "")
T.eq("deleted program cleared", d.config.programs[1], nil)
T.falsy("other devices ignored", d:onMessage("irrig/ffffff/state", "{}"))

-- Import
d:onMessage("irrig/a1b2c3/config/zones", '[{"id":1,"name":"Lawn"},{"id":2,"name":"Hedge"}]')
d:onMessage(
  "irrig/a1b2c3/config/program/2",
  JSON:encode({
    id = 2,
    name = "Evening",
    enabled = true,
    starts = { { type = "sunset", minute = -30 } },
    days = { mode = "weekdays", weekdays = { 1, 3, 5 } },
    steps = { { zone = 1, duration = 600 }, { zone = 2, duration = 300 } },
    adjust = "water_balance",
  })
)
d:onMessage(
  "irrig/a1b2c3/config/system",
  '{"max_zone_runtime":7200,"et0_reference":6,"skip":{"freeze":false,"rain_forecast_mm":3},'
    .. '"dormancy":{"mode":"dates","tmax_c":15,"et0_mm":1.0,"margin_c":3,"resume_days":3,"from":"11-15","to":"03-01"}}'
)
d:onMessage("irrig/a1b2c3/config/location", '{"lat":32.8872,"lon":13.1913,"weather_enabled":true}')
local props = d:importProperties()
T.eq("zone name", props["Zone 2 Name"], "Hedge")
T.eq("program 2", {
  props["Program 2 Enabled"],
  props["Program 2 Name"],
  props["Program 2 Start Times"],
  props["Program 2 Days"],
  props["Program 2 Zones"],
  props["Program 2 Weather Adjust"],
}, { "Yes", "Evening", "sunset-30", "Mon,Wed,Fri", "1=10,2=5", "Yes" })
T.eq("missing program disabled", props["Program 1 Enabled"], "No")
T.eq("max run", props["Max Run Minutes"], "120")
T.eq("freeze off -> empty", props["Freeze Skip C"], "")
T.eq(
  "dormancy imported",
  { props["Winter Shutdown"], props["Shutdown From"], props["Shutdown To"] },
  { "Dates", "11-15", "03-01" }
)
T.eq("location", { props["Latitude"], props["Weather Enabled"] }, { "32.8872", "Yes" })

-------------------------------------------------------------------------------
T.section("Driver in device mode")
-------------------------------------------------------------------------------
local sent = {}
C4.SendToProxy = function(_, binding, command, params)
  sent[#sent + 1] = { binding = binding, command = command, params = params or {} }
end
local function published()
  local out = {}
  for _, m in ipairs(sent) do
    if m.command == "PUBLISH" then
      out[#out + 1] = m.params
    end
  end
  return out
end
local realGetDriverConfigInfo = C4.GetDriverConfigInfo
C4.GetDriverConfigInfo = function(c4, section)
  if section == "minimum_os_version" then
    return "3.3.0"
  end
  return realGetDriverConfigInfo(c4, section)
end
local xml = assert(io.open("drivers/cp_mqtt_irrigation/driver.xml")):read("*a")
for block in xml:gmatch("<property>(.-)</property>") do
  Properties[block:match("<name>(.-)</name>")] = block:match("<default>(.-)</default>") or ""
end
C4.UpdateProperty = function(_, name, value)
  Properties[name] = value
end
Properties["Log Level"] = "2 - Warning"
Properties["Device Topic"] = "irrig/a1b2c3"
ShimSetDevices({
  [900] = { deviceName = "MQTT Broker", driverFileName = "cp_mqtt_broker.c4z" },
  [12345] = { deviceName = "Irrigation", driverFileName = "cp_mqtt_irrigation.c4z" },
})
local ok, startErr = T.capture(function()
  dofile("drivers/cp_mqtt_irrigation/driver.lua")
  OnDriverInit()
  OnDriverLateInit()
end)
T.check("the driver starts", ok, startErr)
T.eq("device mode is the default", Properties["Controller"], "Smart Irrigation device")
sent = {}
T.capture(function()
  ReceivedFromProxy(5002, "BROKER_CONNECTED", {})
end)
local subscribedTopics = {}
for _, m in ipairs(sent) do
  if m.command == "SUBSCRIBE" then
    subscribedTopics[m.params.topic] = true
  end
end
T.truthy("subscribed to the device state", subscribedTopics["irrig/a1b2c3/state"])
T.falsy("no Tasmota topics", subscribedTopics["tele//LWT"] or subscribedTopics["stat//RESULT"])
T.eq("no Tasmota safety Backlog in device mode", #published(), 0)

-- Retained config arrives: the first time, the driver imports it.
T.capture(function()
  ExecuteCommand("MQTT_MESSAGE", { topic = "irrig/a1b2c3/status", payload = "online" })
  ExecuteCommand("MQTT_MESSAGE", { topic = "irrig/a1b2c3/info", payload = '{"model":"SONOFF-4CH","zones":4,"api":1}' })
  ExecuteCommand("MQTT_MESSAGE", { topic = "irrig/a1b2c3/config/rev", payload = "17" })
  ExecuteCommand("MQTT_MESSAGE", {
    topic = "irrig/a1b2c3/config/program/1",
    payload = JSON:encode({
      id = 1,
      name = "Morning",
      enabled = true,
      starts = { { type = "fixed", minute = 330 } },
      days = { mode = "weekdays", weekdays = { 0, 1, 2, 3, 4, 5, 6 } },
      steps = { { zone = 1, duration = 600 } },
      adjust = "percent",
    }),
  })
  ShimFireTimers() -- the import timer
end)
T.eq("imported start time", Properties["Program 1 Start Times"], "05:30")
T.eq("imported zones", Properties["Program 1 Zones"], "1=10")
T.eq("status", Properties["Driver Status"], "Connected")

sent = {}
T.capture(function()
  Properties["Program 1 Zones"] = "1=10,2=5"
  OnPropertyChanged("Program 1 Zones")
end)
local p = published()[1]
T.eq("a program edit goes to the device", p and p.topic, "irrig/a1b2c3/cmd/config/program/1")
T.eq("with the new steps", p and JSON:decode(p.payload).steps[2], { zone = 2, duration = 300 })
T.eq("not retained", p and p.retain, "false")

sent = {}
T.capture(function()
  ExecuteCommand("Start Zone", { Zone = "3", Minutes = "2" })
  ExecuteCommand("Run Program", { Program = "1", ["Ignore Weather"] = "Yes" })
  ExecuteCommand("Set Rain Delay", { Hours = "30" })
  ExecuteCommand("Stop All", {})
end)
local topics = {}
for _, m in ipairs(published()) do
  topics[#topics + 1] = m.topic .. " " .. m.payload
end
local all = table.concat(topics, "\n")
T.contains("Start Zone", all, 'irrig/a1b2c3/cmd/zone/3 {"action":"on","duration":120}')
T.contains("Run Program", all, "irrig/a1b2c3/cmd/program/1")
T.contains("Rain delay rounded up to days", all, 'irrig/a1b2c3/cmd/rain_delay {"days":2}')
T.contains("Stop All", all, "irrig/a1b2c3/cmd/stop_all")

T.capture(function()
  ExecuteCommand("MQTT_MESSAGE", {
    topic = "irrig/a1b2c3/state",
    payload = '{"mode":"auto","running":{"phase":"run","zone":2,"program":1,"remaining":60},"zones":[{"id":2,"on":true,"remaining":60}]}',
  })
end)
T.eq("watering shown", Properties["Watering"], "run zone 2, 1:00 left")
T.eq("current program", Properties["Current Program"], "Morning")

T.finish()
