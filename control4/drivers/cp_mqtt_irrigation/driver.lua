--- MQTT Irrigation Driver
--- Two modes:
---   * Tasmota relays: a plain Tasmota relay board (Sonoff 4CH and the like)
---     switching 24VAC valves. The driver runs the zones, programs, sequences
---     and the weather adjustment; Tasmota only switches the relays, with
---     PulseTime as a last-resort cap and PowerOnState 0.
---   * Evapo device: our own firmware (ESP32 or Sonoff) runs all of
---     that itself; the driver parametrizes it and sends live commands over
---     the Evapo MQTT v1 interface.

require("lib.utils")
require("drivers-common-public.global.handlers")
require("drivers-common-public.global.lib")
require("drivers-common-public.global.timer")

local log = require("lib.logging")
local persist = require("lib.persist")
local http = require("lib.http")

local AutoBind = require("mqtt.autobind")
local Irrigation = require("mqtt.irrigation")
local Device = require("mqtt.irrigation_device")

local MQTT_BINDING = 5002

local MANUAL = "(None - manual)"
local SELECTION_PERSIST_KEY = "DiscoveredSelection"
local STATE_PERSIST_KEY = "IrrigationState"
local WEATHER_PERSIST_KEY = "Weather"

local IMPORTED_PERSIST_KEY = "DeviceImported"
local DEVICE_MODE = "Evapo device"

local TICK_SECONDS = 5
local WEATHER_REFRESH = 3 * 60 * 60 -- seconds

--- @type table
local controller
--- @type table
local device
local subscribed = {}
local brokerConnected = false
local discoveredChoices = {}
local discoveredSelection = nil
local lastWeatherFetch = 0
local lastVariables = {}

local function now()
  return os.time()
end

local function prop(name)
  local v = Properties[name]
  if v == nil then
    return ""
  end
  return v
end

local function deviceId()
  return tostring(C4:GetDeviceID())
end

local LEGACY_DEVICE_MODE = "Smart Irrigation device" -- name before the Evapo rename

local function isDevice()
  local c = prop("Controller")
  return c == DEVICE_MODE or c == LEGACY_DEVICE_MODE
end

-----------------------------------------------------------------------
-- Variables
-----------------------------------------------------------------------

local VARIABLES = {
  { name = "WATERING", type = "BOOL", default = "0" },
  { name = "ACTIVE_ZONES", type = "STRING", default = "" },
  { name = "CURRENT_PROGRAM", type = "STRING", default = "" },
  { name = "REMAINING_SECONDS", type = "NUMBER", default = "0" },
  { name = "DEVICE_ONLINE", type = "BOOL", default = "0" },
  { name = "RAIN_DELAY", type = "BOOL", default = "0" },
  { name = "WEATHER_ADJUST_PERCENT", type = "NUMBER", default = "100" },
  { name = "WEATHER_SKIP", type = "BOOL", default = "0" },
  { name = "WINTER_SHUTDOWN", type = "BOOL", default = "0" },
}
for z = 1, Irrigation.MAX_ZONES do
  VARIABLES[#VARIABLES + 1] = { name = "ZONE_" .. z .. "_ON", type = "BOOL", default = "0" }
end

local function addVariables()
  for _, v in ipairs(VARIABLES) do
    C4:AddVariable(v.name, v.default, v.type, true, false)
  end
end

local function setVariable(name, value)
  value = tostring(value)
  if lastVariables[name] ~= value then
    lastVariables[name] = value
    C4:SetVariable(name, value)
  end
end

local function b(v)
  return v and "1" or "0"
end

-----------------------------------------------------------------------
-- State shown in Composer and variables
-----------------------------------------------------------------------

local function saveState()
  if controller == nil then
    return
  end
  -- Runs survive a driver restart, so a valve that is open gets its OFF.
  local runs = {}
  for z, run in pairs(controller.runs) do
    runs[tostring(z)] = { endsAt = run.endsAt, seconds = run.seconds, source = run.source, seq = run.seq }
  end
  persist:set(STATE_PERSIST_KEY, {
    runs = runs,
    queue = controller.queue,
    rainDelayUntil = controller.rainDelayUntil,
    started = controller.started,
  })
end

local refreshDeviceStatus

local function refreshStatus()
  if controller == nil then
    return
  end
  if isDevice() then
    refreshDeviceStatus()
    return
  end
  local t = now()
  local zones = controller:activeZones()
  local names = {}
  for _, z in ipairs(zones) do
    names[#names + 1] = controller:zoneName(z)
  end
  UpdateProperty("Watering", controller:statusText(t))
  UpdateProperty("Current Program", controller:currentProgram() or "")
  if controller.rainDelayUntil > t then
    UpdateProperty("Rain Delay Until", os.date("%Y-%m-%d %H:%M", controller.rainDelayUntil))
  else
    UpdateProperty("Rain Delay Until", "")
  end
  local online = controller.online
  local status
  if not brokerConnected then
    status = "Broker disconnected"
  elseif IsEmpty(controller.cfg.topic) then
    status = "Set the Tasmota Topic or pick a Discovered Device"
  elseif online == false then
    status = "Device offline"
  elseif online == true then
    status = "Connected"
  else
    status = "Waiting for the device"
  end
  UpdateProperty("Driver Status", status)
  local _, safetyText = controller:safetyStatus()
  UpdateProperty("Safety Status", safetyText)

  setVariable("WATERING", b(controller:isWatering()))
  setVariable("ACTIVE_ZONES", table.concat(names, ", "))
  setVariable("CURRENT_PROGRAM", controller:currentProgram() or "")
  setVariable("REMAINING_SECONDS", controller:remaining(t))
  setVariable("DEVICE_ONLINE", b(online == true))
  setVariable("RAIN_DELAY", b(controller.rainDelayUntil > t))
  local w = controller.weather
  setVariable("WEATHER_ADJUST_PERCENT", w and w.percent or 100)
  setVariable("WEATHER_SKIP", b(w and w.skip))
  for z = 1, Irrigation.MAX_ZONES do
    setVariable("ZONE_" .. z .. "_ON", b(controller.runs[z] ~= nil))
  end
end

local function onChange()
  saveState()
  refreshStatus()
end

local function onEvent(name, data)
  data = data or {}
  if data.zone then
    setVariable("LAST_ZONE", data.zone)
  end
  log:debug("Event %s %s", name, data)
  C4:FireEvent(name)
end

-----------------------------------------------------------------------
-- MQTT
-----------------------------------------------------------------------

local function publish(topic, payload)
  if not brokerConnected then
    log:warn("Not connected to the broker; dropped %s %s", topic, payload)
    return
  end
  log:debug("Publish %s %s", topic, payload)
  SendToProxy(MQTT_BINDING, "PUBLISH", { topic = topic, payload = payload, qos = "1", retain = "false" })
end

local function syncSubscriptions()
  if not brokerConnected then
    return
  end
  local wanted = {}
  for _, t in ipairs(isDevice() and device:subscriptions() or controller:subscriptions()) do
    wanted[t] = true
  end
  for t in pairs(subscribed) do
    if not wanted[t] then
      SendToProxy(MQTT_BINDING, "UNSUBSCRIBE", { topic = t, device_id = deviceId() })
      subscribed[t] = nil
    end
  end
  for t in pairs(wanted) do
    if not subscribed[t] then
      SendToProxy(MQTT_BINDING, "SUBSCRIBE", { topic = t, qos = "1", device_id = deviceId() })
      subscribed[t] = true
    end
  end
end

local function onDeviceReady()
  if isDevice() or not brokerConnected or IsEmpty(controller.cfg.topic) then
    return
  end
  if prop("Apply Safety Settings") == "Yes" then
    controller:applySafety()
  else
    publish(controller:topic("cmnd", "Backlog"), controller:safetyQueryBacklog())
  end
  controller:requestState()
end

-----------------------------------------------------------------------
-- Configuration
-----------------------------------------------------------------------

local function buildPrograms(zoneCount)
  local programs = {}
  local notes = {}
  for i = 1, Irrigation.MAX_PROGRAMS do
    local pre = "Program " .. i .. " "
    local times, errT = Irrigation.parseTimes(prop(pre .. "Start Times"))
    local days, errD = Irrigation.parseDays(prop(pre .. "Days"))
    local steps, errS = Irrigation.parseSteps(prop(pre .. "Zones"), zoneCount)
    for _, e in pairs({ errT or false, errD or false, errS or false }) do
      if e then
        notes[#notes + 1] = "P" .. i .. ": " .. e
      end
    end
    programs[#programs + 1] = {
      index = i,
      name = IsEmpty(prop(pre .. "Name")) and ("Program " .. i) or prop(pre .. "Name"),
      enabled = prop(pre .. "Enabled") == "Yes",
      times = times,
      days = days,
      steps = steps,
      weather = prop(pre .. "Weather Adjust") ~= "No",
    }
  end
  return programs, notes
end

local TASMOTA_ONLY = {
  "Discovered Device",
  "Tasmota Topic",
  "Full Topic",
  "Zone Count",
  "Apply Safety Settings",
  "Resume After Device Restart",
  "Safety Status",
  "Min Adjustment Percent",
  "Weather Today",
  "Weather Updated",
}
local DEVICE_ONLY = {
  "Device Topic",
  "Device Info",
  "Last Config Result",
  "Weather Mode",
  "Winter Shutdown Settings",
  "Season",
  "Winter Shutdown",
  "Shutdown Max Temp C",
  "Shutdown ET0 mm",
  "Shutdown Margin C",
  "Shutdown Resume Days",
  "Shutdown From",
  "Shutdown To",
}

function updateVisibility()
  local dev = isDevice()
  for _, name in ipairs(TASMOTA_ONLY) do
    C4:SetPropertyAttribs(name, dev and 1 or 0)
  end
  for _, name in ipairs(DEVICE_ONLY) do
    C4:SetPropertyAttribs(name, dev and 0 or 1)
  end
end

local function applyConfig()
  local zoneCount = tonumber(prop("Zone Count")) or 4
  if isDevice() and device:zoneCount() then
    zoneCount = math.min(device:zoneCount(), Irrigation.MAX_ZONES)
  end
  local names = {}
  for z = 1, Irrigation.MAX_ZONES do
    names[z] = prop("Zone " .. z .. " Name")
    C4:SetPropertyAttribs("Zone " .. z .. " Name", z <= zoneCount and 0 or 1)
  end
  local programs, notes = buildPrograms(zoneCount)
  local mac = discoveredSelection and discoveredSelection.mac or ""
  controller:configure({
    topic = prop("Tasmota Topic"),
    fullTopic = IsEmpty(prop("Full Topic")) and "%prefix%/%topic%/" or prop("Full Topic"),
    deviceId = mac:gsub("[^%x]", ""):sub(-6):upper(),
    zoneCount = zoneCount,
    zoneNames = names,
    maxRunMinutes = tonumber(prop("Max Run Minutes")) or 60,
    gapSeconds = tonumber(prop("Zone Gap Seconds")) or 0,
    resume = prop("Resume After Device Restart") ~= "No",
    programs = programs,
  })
  device:setBase(prop("Device Topic"))
  updateVisibility()
  UpdateProperty("Program Errors", #notes > 0 and table.concat(notes, "; ") or "None")
  if #notes > 0 then
    log:warn("Program settings: %s", table.concat(notes, "; "))
  end
  syncSubscriptions()
  refreshStatus()
end

-----------------------------------------------------------------------
-- Weather
-----------------------------------------------------------------------

local function weatherConfig()
  return {
    referenceEt0 = tonumber(prop("Reference ET0 mm per day")) or 5,
    minPercent = tonumber(prop("Min Adjustment Percent")) or 30,
    maxPercent = tonumber(prop("Max Adjustment Percent")) or 150,
    rainSkipMm = tonumber(prop("Rain Skip mm")) or 6,
    freezeC = tonumber(prop("Freeze Skip C")),
  }
end

local function applyWeather(body)
  local result = Irrigation.weatherAdjust(body, os.date("%Y-%m-%d"), weatherConfig())
  local text = string.format("%d%%", result.percent)
  if result.skip then
    text = "Skip: " .. tostring(result.reason)
  end
  UpdateProperty("Weather Today", result.summary or "")
  UpdateProperty("Weather Adjustment", text)
  controller:setWeather(result)
  log:info("Weather: %s -> %s", result.summary or "", text)
end

local function fetchWeather(force)
  if isDevice() then
    return -- the device fetches its own forecast
  end
  if prop("Weather Enabled") ~= "Yes" then
    controller:setWeather(nil)
    UpdateProperty("Weather Adjustment", "Off (100%)")
    return
  end
  local lat, lon = tonumber(prop("Latitude")), tonumber(prop("Longitude"))
  if lat == nil or lon == nil then
    UpdateProperty("Weather Adjustment", "Set Latitude and Longitude")
    controller:setWeather(nil)
    return
  end
  local t = now()
  if not force and t - lastWeatherFetch < WEATHER_REFRESH then
    return
  end
  lastWeatherFetch = t
  http:get(Irrigation.weatherUrl(lat, lon), { ["Accept"] = "application/json" }):next(function(response)
    local body = response.body
    if type(body) == "string" then
      local ok, decoded = pcall(JSON.decode, JSON, body)
      body = ok and decoded or nil
    end
    if type(body) ~= "table" then
      log:warn("Weather: could not read the Open-Meteo response")
      return
    end
    persist:set(WEATHER_PERSIST_KEY, body)
    UpdateProperty("Weather Updated", os.date("%Y-%m-%d %H:%M"))
    applyWeather(body)
  end, function(err)
    log:warn("Weather: %s", type(err) == "table" and err.error or tostring(err))
    lastWeatherFetch = t - WEATHER_REFRESH + 15 * 60 -- try again in 15 minutes
  end)
end

-----------------------------------------------------------------------
-- Timer
-----------------------------------------------------------------------

local function tick()
  if isDevice() then
    return -- the device keeps its own time
  end
  local t = now()
  controller:tick(t)
  controller:checkSchedule(t, os.date("*t", t))
  fetchWeather(false)
  setVariable("REMAINING_SECONDS", controller:remaining(t))
  if controller:isWatering() then
    UpdateProperty("Watering", controller:statusText(t))
  end
end

-----------------------------------------------------------------------
-- Driver lifecycle
-----------------------------------------------------------------------

local function connectToBroker()
  local function try()
    local ok, err = pcall(AutoBind.connectSelf, MQTT_BINDING)
    if not ok then
      log:warn("Could not connect to the MQTT Broker driver automatically: %s", err)
    end
  end
  try()
  SetTimer("AutoBind", 15 * ONE_SECOND, try)
end

local function restoreState()
  local s = persist:get(STATE_PERSIST_KEY, nil)
  if type(s) ~= "table" then
    return
  end
  for z, run in pairs(s.runs or {}) do
    local zone = tonumber(z)
    if zone then
      run.graceUntil = 0
      controller.runs[zone] = run
    end
  end
  controller.queue = s.queue or {}
  controller.rainDelayUntil = tonumber(s.rainDelayUntil) or 0
  controller.started = s.started or {}
end

function OnDriverInit()
  C4:AllowExecute(true)
  gInitialized = false
  log:setLogName(C4:GetDeviceData(C4:GetDeviceID(), "name"))
  log:setLogLevel(Properties["Log Level"])
  log:setLogMode(Properties["Log Mode"])
  log:trace("OnDriverInit()")
  controller = Irrigation.new({
    publish = publish,
    onEvent = onEvent,
    onChange = onChange,
    log = log,
  })
  device = Device.new({
    publish = publish,
    onEvent = onEvent,
    onChange = function()
      onDeviceChange()
    end,
    log = log,
  })
  discoveredSelection = persist:get(SELECTION_PERSIST_KEY, nil)
  addVariables()
  C4:AddVariable("LAST_ZONE", "0", "NUMBER", true, false)
end

function OnDriverLateInit()
  log:trace("OnDriverLateInit()")
  if not CheckMinimumVersion("Driver Status") then
    return
  end
  UpdateProperty("Driver Status", "Initializing")
  for p, _ in pairs(Properties) do
    local status, err = pcall(OnPropertyChanged, p)
    if not status and err ~= nil then
      log:error(err)
    end
  end
  gInitialized = true
  restoreState()
  applyConfig()
  local cached = persist:get(WEATHER_PERSIST_KEY, nil)
  if type(cached) == "table" and prop("Weather Enabled") == "Yes" then
    applyWeather(cached)
  end
  connectToBroker()
  SendToProxy(MQTT_BINDING, "GET_STATUS", {}, "NOTIFY")
  SetTimer("Tick", TICK_SECONDS * ONE_SECOND, tick, true)
  fetchWeather(true)
end

function OnDriverDestroyed()
  CancelTimer("Tick")
  CancelTimer("AutoBind")
end

-----------------------------------------------------------------------
-- Property change handlers
-----------------------------------------------------------------------

function OPC.Driver_Version()
  C4:UpdateProperty("Driver Version", C4:GetDriverConfigInfo("version"))
end

function OPC.Log_Mode(propertyValue)
  log:setLogMode(propertyValue)
  CancelTimer("LogMode")
  if not log:isEnabled() then
    return
  end
  log:warn("Log mode '%s' will expire in 3 hours", propertyValue)
  SetTimer("LogMode", 3 * ONE_HOUR, function()
    log:warn("Setting log mode to 'Off' (timer expired)")
    UpdateProperty("Log Mode", "Off", true)
  end)
end

function OPC.Log_Level(propertyValue)
  log:setLogLevel(propertyValue)
  local debug = log:getLogLevel() >= 6 and log:isPrintEnabled()
  DEBUGPRINT, DEBUG_TIMER, DEBUG_RFN, DEBUG_URL = debug, debug, debug, debug
end

local function handlerName(name)
  local s = string.gsub(name, "%W", "_")
  s = string.gsub(s, "[_]+", "_")
  s = string.gsub(s, "^[_| ]+", "")
  s = string.gsub(s, "[_| ]+$", "")
  return s
end

local CONFIG_PROPERTIES = {
  "Tasmota Topic",
  "Full Topic",
  "Zone Count",
  "Max Run Minutes",
  "Zone Gap Seconds",
  "Resume After Device Restart",
}
for z = 1, Irrigation.MAX_ZONES do
  CONFIG_PROPERTIES[#CONFIG_PROPERTIES + 1] = "Zone " .. z .. " Name"
end
for i = 1, Irrigation.MAX_PROGRAMS do
  for _, f in ipairs({ "Enabled", "Name", "Start Times", "Days", "Zones", "Weather Adjust" }) do
    CONFIG_PROPERTIES[#CONFIG_PROPERTIES + 1] = "Program " .. i .. " " .. f
  end
end

local function onConfigPropertyChanged()
  if gInitialized then
    applyConfig()
  end
end

for _, name in ipairs(CONFIG_PROPERTIES) do
  OPC[handlerName(name)] = onConfigPropertyChanged
end

--- Changing the cap or the zone count re-applies the device safety settings.
local function onSafetyPropertyChanged()
  if gInitialized then
    applyConfig()
    onDeviceReady()
  end
end
OPC.Max_Run_Minutes = onSafetyPropertyChanged
OPC.Zone_Count = onSafetyPropertyChanged
OPC.Apply_Safety_Settings = onSafetyPropertyChanged
OPC.Tasmota_Topic = onSafetyPropertyChanged
OPC.Full_Topic = onSafetyPropertyChanged

local function onWeatherPropertyChanged()
  if gInitialized then
    fetchWeather(true)
  end
end
for _, name in ipairs({
  "Weather Enabled",
  "Latitude",
  "Longitude",
  "Reference ET0 mm per day",
  "Min Adjustment Percent",
  "Max Adjustment Percent",
  "Rain Skip mm",
  "Freeze Skip C",
}) do
  OPC[handlerName(name)] = onWeatherPropertyChanged
end

-----------------------------------------------------------------------
-- Discovery: pick a Tasmota relay board, the topic and zones follow
-----------------------------------------------------------------------

local function requestDiscoveredList()
  SendToProxy(MQTT_BINDING, "GET_TASMOTA_DEVICES", { device_id = deviceId() })
end

local function requestDiscoveredDevice(mac)
  SendToProxy(MQTT_BINDING, "GET_TASMOTA_DEVICE", { device_id = deviceId(), mac = mac })
end

local function updateDiscoveredList()
  local labels = {}
  for label in pairs(discoveredChoices) do
    labels[#labels + 1] = label
  end
  table.sort(labels, function(a, c)
    return a:lower() < c:lower()
  end)
  local current = MANUAL
  if discoveredSelection ~= nil then
    current = discoveredSelection.label
    if discoveredChoices[current] == nil then
      labels[#labels + 1] = current
    end
  end
  table.insert(labels, 1, MANUAL)
  C4:UpdatePropertyList("Discovered Device", table.concat(labels, ","), current)
end

--- Settings from a Tasmota discovery record (see mqtt.tasmota parse()).
local function applyDiscoveredDevice(dev)
  local relays = 0
  for _, v in ipairs(dev.relays or {}) do
    if v ~= 0 then
      relays = relays + 1
    end
  end
  local settings = {
    ["Tasmota Topic"] = dev.topic,
    ["Full Topic"] = dev.fullTopic or "%prefix%/%topic%/",
  }
  if relays > 0 then
    settings["Zone Count"] = tostring(math.min(relays, Irrigation.MAX_ZONES))
  end
  for z = 1, math.min(relays, Irrigation.MAX_ZONES) do
    local fn = (dev.friendlyNames or {})[z]
    if not IsEmpty(fn) and IsEmpty(prop("Zone " .. z .. " Name")) then
      settings["Zone " .. z .. " Name"] = fn
    end
  end
  for name, value in pairs(settings) do
    if Properties[name] ~= value then
      UpdateProperty(name, value)
      Properties[name] = value
    end
  end
  local p = dev.prefixes or {}
  controller.cfg.prefixes = { cmnd = p[1] or "cmnd", stat = p[2] or "stat", tele = p[3] or "tele" }
  controller.cfg.hostname = dev.hostname or ""
  controller.cfg.online = dev.online or "Online"
  controller.cfg.offline = dev.offline or "Offline"
  controller.cfg.stateOn = dev.stateOn or "ON"
  controller.cfg.stateOff = dev.stateOff or "OFF"
  log:info("Using Tasmota device %s (%s), %d relays", tostring(dev.name), tostring(dev.topic), relays)
  applyConfig()
  onDeviceReady()
end

function OPC.Discovered_Device(propertyValue)
  if not gInitialized then
    return
  end
  if IsEmpty(propertyValue) or propertyValue == MANUAL then
    discoveredSelection = nil
    persist:set(SELECTION_PERSIST_KEY, nil)
    return
  end
  local choice = discoveredChoices[propertyValue]
  if choice == nil then
    return -- the stored selection, shown before the list arrived
  end
  discoveredSelection = { mac = choice.mac, label = propertyValue }
  persist:set(SELECTION_PERSIST_KEY, discoveredSelection)
  requestDiscoveredDevice(choice.mac)
end

function EC.TASMOTA_DEVICES(tParams)
  local ok, list = pcall(JSON.decode, JSON, Select(tParams, "devices") or "[]")
  if not ok or type(list) ~= "table" then
    log:warn("Could not read the discovered device list")
    return
  end
  discoveredChoices = {}
  for _, dev in ipairs(list) do
    -- Tasmota only (Shelly, Zigbee and ESPSomfy summaries carry a type), with outputs.
    if dev.mac and dev.topic and type(dev.loads) == "table" and #dev.loads > 0 and dev.type == nil then
      local label = string.format("%s [%s]", tostring(dev.name), tostring(dev.topic)):gsub(",", " ")
      discoveredChoices[label] = { mac = dev.mac }
      if discoveredSelection and discoveredSelection.mac == dev.mac and discoveredSelection.label ~= label then
        discoveredSelection.label = label
        persist:set(SELECTION_PERSIST_KEY, discoveredSelection)
      end
    end
  end
  updateDiscoveredList()
end

function EC.TASMOTA_DEVICE(tParams)
  local mac = Select(tParams, "mac")
  if discoveredSelection == nil or mac ~= discoveredSelection.mac then
    return
  end
  local payload = Select(tParams, "device") or ""
  if payload == "" then
    log:warn("The broker does not know the selected device any more")
    return
  end
  local ok, dev = pcall(JSON.decode, JSON, payload)
  if not ok or type(dev) ~= "table" then
    log:warn("Could not read discovered device %s", mac)
    return
  end
  applyDiscoveredDevice(dev)
end

function RFP.TASMOTA_DEVICES_CHANGED(idBinding)
  if idBinding ~= MQTT_BINDING then
    return
  end
  requestDiscoveredList()
end

-----------------------------------------------------------------------
-- Broker connection
-----------------------------------------------------------------------

function RFP.BROKER_CONNECTED(idBinding)
  if idBinding ~= MQTT_BINDING then
    return
  end
  brokerConnected = true
  subscribed = {}
  syncSubscriptions()
  requestDiscoveredList()
  if discoveredSelection ~= nil then
    requestDiscoveredDevice(discoveredSelection.mac)
  end
  onDeviceReady()
  refreshStatus()
end

function RFP.BROKER_DISCONNECTED(idBinding)
  if idBinding ~= MQTT_BINDING then
    return
  end
  brokerConnected = false
  subscribed = {}
  refreshStatus()
end

OBC[MQTT_BINDING] = function(idBinding, strClass, bIsBound)
  brokerConnected = false
  subscribed = {}
  refreshStatus()
  if bIsBound then
    SendToProxy(MQTT_BINDING, "GET_STATUS", {}, "NOTIFY")
  end
end

function EC.MQTT_MESSAGE(tParams)
  local topic = Select(tParams, "topic")
  local payload = Select(tParams, "payload") or ""
  if IsEmpty(topic) then
    return
  end
  log:debug("Received MQTT message: topic=%s payload=%s", topic, payload)
  if isDevice() then
    device:onMessage(topic, payload)
    return
  end
  local wasOnline = controller.online
  controller:onMessage(topic, payload, now())
  if controller.online == true and wasOnline ~= true then
    onDeviceReady()
  end
end

-----------------------------------------------------------------------
-- Programming commands and actions
-----------------------------------------------------------------------

local function num(tParams, key)
  return tonumber(Select(tParams, key))
end

function EC.Start_Zone(tParams)
  if isDevice() then
    device:startZone(num(tParams, "Zone"), (num(tParams, "Minutes") or 10) * 60)
    return
  end
  local ok, err = controller:startZone(num(tParams, "Zone"), (num(tParams, "Minutes") or 0) * 60, now(), "Manual")
  if not ok then
    log:warn("Start Zone: %s", err)
  end
end

function EC.Stop_Zone(tParams)
  if isDevice() then
    device:stopZone(num(tParams, "Zone"))
    return
  end
  controller:stopZone(num(tParams, "Zone"), now(), "stopped")
end

function EC.Stop_All()
  if isDevice() then
    device:stopAll()
    return
  end
  controller:stopAll(now(), "stop all")
end

function EC.Run_Program(tParams)
  local ignore = Select(tParams, "Ignore Weather") == "Yes"
  if isDevice() then
    device:runProgram(num(tParams, "Program"), not ignore)
    return
  end
  controller:runProgram(num(tParams, "Program"), now(), { manual = ignore })
end

function EC.Set_Rain_Delay(tParams)
  if isDevice() then
    device:setRainDelayDays(math.ceil((num(tParams, "Hours") or 24) / 24))
    return
  end
  controller:setRainDelay(num(tParams, "Hours") or 24, now())
end

function EC.Clear_Rain_Delay()
  if isDevice() then
    device:setRainDelayDays(0)
    return
  end
  controller:setRainDelay(0, now())
end

-- Actions tab
function EC.StopAll()
  EC.Stop_All()
end

function EC.ApplySafetySettings()
  if isDevice() then
    log:print("Evapo devices enforce their own run caps")
    return
  end
  if IsEmpty(controller.cfg.topic) then
    log:print("Set the Tasmota Topic first")
    return
  end
  controller:applySafety()
  log:print("Sent: %s", controller:safetyBacklog())
end

function EC.RefreshWeather()
  if isDevice() then
    device:refreshWeather()
    return
  end
  fetchWeather(true)
end

function EC.TestZones()
  if isDevice() then
    log:print("Test Zones is for Tasmota relays; use Start Zone on a Evapo device")
    return
  end
  -- One minute per zone, one after another: checks the wiring.
  local steps = {}
  for z = 1, controller.cfg.zoneCount do
    steps[#steps + 1] = { zone = z, seconds = 60, source = "Zone Test" }
  end
  for _, s in ipairs(steps) do
    controller.queue[#controller.queue + 1] = s
  end
  controller:tick(now())
  onChange()
end

function EC.PrintStatus()
  if isDevice() then
    log:print("Device: %s (%s)", device.base, device:infoText())
    log:print("Online: %s", tostring(device.online))
    log:print("Status: %s", device:statusText())
    log:print("Config rev: %s", tostring(device.config.rev))
    for n = 1, Device.MAX_PROGRAMS do
      local p = device.config.programs[n]
      if type(p) == "table" then
        log:print(
          "Program %d %s: %s, %s, %s, zones %s",
          n,
          tostring(p.name),
          p.enabled and "on" or "off",
          Device.formatStarts(p.starts),
          Device.formatDays(p.days),
          Device.formatSteps(p.steps)
        )
      end
    end
    return
  end
  local t = now()
  local lines = {
    "Status: " .. controller:statusText(t),
    "Device: " .. (controller.online == true and "online" or controller.online == false and "offline" or "unknown"),
    "Safety: " .. select(2, controller:safetyStatus()),
    "Rain delay: "
      .. (controller.rainDelayUntil > t and os.date("%Y-%m-%d %H:%M", controller.rainDelayUntil) or "none"),
    "Weather: "
      .. (controller.weather and (controller.weather.summary .. ", " .. controller.weather.percent .. "%") or "off"),
  }
  for _, p in ipairs(controller.cfg.programs) do
    local steps = {}
    for _, s in ipairs(p.steps) do
      steps[#steps + 1] = s.zone .. "=" .. (s.seconds / 60)
    end
    lines[#lines + 1] = string.format(
      "%s: %s, %d start time(s), zones %s",
      p.name,
      p.enabled and "on" or "off",
      #p.times,
      table.concat(steps, ",")
    )
  end
  for _, l in ipairs(lines) do
    log:print(l)
  end
end

-----------------------------------------------------------------------
-- Evapo device mode
-----------------------------------------------------------------------

refreshDeviceStatus = function()
  local status
  if not brokerConnected then
    status = "Broker disconnected"
  elseif device.base == "" then
    status = "Set the Device Topic (irrig/<id>)"
  elseif device.online == false then
    status = "Device offline"
  elseif device.online == true then
    status = "Connected"
  else
    status = "Waiting for the device"
  end
  UpdateProperty("Driver Status", status)
  UpdateProperty("Device Info", device:infoText())
  UpdateProperty("Watering", device:statusText())
  UpdateProperty("Current Program", device:currentProgram() or "")
  UpdateProperty("Rain Delay Until", device:rainDelayUntil() or "")
  local r = device.lastResult
  if r then
    UpdateProperty(
      "Last Config Result",
      string.format("%s %s%s", tostring(r.target), r.ok and "OK" or "rejected: ", r.ok and "" or tostring(r.error))
    )
  end
  local w = device.weather
  if type(w) == "table" then
    local text = string.format("%s%%, ET0 %s mm", tostring(w.factor or 100), tostring(w.et0 or "?"))
    if device:weatherSkip() then
      text = "Skip: " .. tostring(w.skip)
    end
    UpdateProperty("Weather Adjustment", text)
  end
  local names = {}
  for _, z in ipairs(device:activeZones()) do
    names[#names + 1] = (prop("Zone " .. z .. " Name") ~= "" and prop("Zone " .. z .. " Name")) or ("Zone " .. z)
  end
  setVariable("WATERING", b(device:isWatering()))
  setVariable("ACTIVE_ZONES", table.concat(names, ", "))
  setVariable("CURRENT_PROGRAM", device:currentProgram() or "")
  setVariable("REMAINING_SECONDS", device:remaining())
  setVariable("DEVICE_ONLINE", b(device.online == true))
  setVariable("RAIN_DELAY", b(device:rainDelayUntil() ~= nil))
  setVariable("WEATHER_ADJUST_PERCENT", device:weatherFactor() or 100)
  setVariable("WEATHER_SKIP", b(device:weatherSkip()))
  setVariable("WINTER_SHUTDOWN", b(device:dormant()))
  UpdateProperty("Season", device:seasonText())
  for z = 1, Irrigation.MAX_ZONES do
    setVariable("ZONE_" .. z .. "_ON", b(device.zones[z] ~= nil and device.zones[z].on))
  end
end

local function deviceProgram(i)
  local pre = "Program " .. i .. " "
  local zoneCount = device:zoneCount() or Irrigation.MAX_ZONES
  local steps, err = Irrigation.parseSteps(prop(pre .. "Zones"), zoneCount)
  if err then
    return nil, err
  end
  return {
    name = IsEmpty(prop(pre .. "Name")) and ("Program " .. i) or prop(pre .. "Name"),
    enabled = prop(pre .. "Enabled") == "Yes",
    startsText = prop(pre .. "Start Times"),
    daysText = prop(pre .. "Days"),
    steps = steps,
    weather = prop(pre .. "Weather Adjust") ~= "No",
    adjustMode = prop("Weather Mode") == "Water Balance" and "water_balance" or "percent",
    gap = tonumber(prop("Zone Gap Seconds")) or 0,
  }
end

local function pushProgram(i)
  local p, err = deviceProgram(i)
  if p == nil then
    log:warn("Program %d not sent: %s", i, err)
    return
  end
  if #p.steps == 0 then
    if device.config.programs[i] ~= nil then
      device:configure("program/" .. i, { delete = true })
    end
    return
  end
  local payload, perr = Device.programPayload(p, os.date("%Y-%m-%d"))
  if payload == nil then
    log:warn("Program %d not sent: %s", i, perr)
    return
  end
  device:configure("program/" .. i, payload)
end

local function pushZone(z)
  local n = device:zoneCount()
  if n == nil or z > n then
    return
  end
  device:configure("zone/" .. z, { name = prop("Zone " .. z .. " Name") })
end

local function pushSystem()
  device:configure(
    "system",
    Device.systemPayload({
      maxRunMinutes = tonumber(prop("Max Run Minutes")),
      referenceEt0 = tonumber(prop("Reference ET0 mm per day")),
      maxPercent = tonumber(prop("Max Adjustment Percent")),
      rainSkipMm = tonumber(prop("Rain Skip mm")),
      freezeC = tonumber(prop("Freeze Skip C")),
      dormancyMode = (prop("Winter Shutdown") ~= "" and prop("Winter Shutdown") or "Climate"):lower(),
      dormancyTmax = prop("Shutdown Max Temp C"),
      dormancyEt0 = prop("Shutdown ET0 mm"),
      dormancyMargin = prop("Shutdown Margin C"),
      dormancyResumeDays = prop("Shutdown Resume Days"),
      dormancyFrom = prop("Shutdown From"),
      dormancyTo = prop("Shutdown To"),
    })
  )
end

local function pushLocation()
  device:configure(
    "location",
    Device.locationPayload({
      lat = prop("Latitude"),
      lon = prop("Longitude"),
      enabled = prop("Weather Enabled") == "Yes",
    })
  )
end

local function pushAll()
  if not brokerConnected or device.base == "" then
    log:print("Not connected to the device")
    return
  end
  for z = 1, Irrigation.MAX_ZONES do
    pushZone(z)
  end
  for i = 1, Irrigation.MAX_PROGRAMS do
    pushProgram(i)
  end
  pushSystem()
  pushLocation()
  persist:set(IMPORTED_PERSIST_KEY, device.base)
end

local function importFromDevice()
  local props = device:importProperties()
  local count = 0
  for name, value in pairs(props) do
    if Properties[name] ~= nil and Properties[name] ~= value then
      UpdateProperty(name, value)
      Properties[name] = value
      count = count + 1
    end
  end
  persist:set(IMPORTED_PERSIST_KEY, device.base)
  log:print("Imported the device settings (%d properties changed)", count)
  applyConfig()
end

--- Called on every device message. The first time a device is seen, its
--- settings are imported, so the driver starts out mirroring the device.
function onDeviceChange()
  refreshDeviceStatus()
  if device.config.rev ~= nil and persist:get(IMPORTED_PERSIST_KEY, nil) ~= device.base then
    -- Give the other retained config topics a moment to arrive.
    if not Timer.DeviceImport then
      SetTimer("DeviceImport", 3 * ONE_SECOND, function()
        CancelTimer("DeviceImport")
        if persist:get(IMPORTED_PERSIST_KEY, nil) ~= device.base then
          importFromDevice()
        end
      end)
    end
  end
end

-- Property changes in device mode go to the device, one object at a time.
local function wrap(name, fn)
  local h = handlerName(name)
  local prev = OPC[h]
  OPC[h] = function(value)
    if prev then
      prev(value)
    end
    if gInitialized and isDevice() and brokerConnected and device.base ~= "" then
      fn()
    end
  end
end

for i = 1, Irrigation.MAX_PROGRAMS do
  for _, f in ipairs({ "Enabled", "Name", "Start Times", "Days", "Zones", "Weather Adjust" }) do
    wrap("Program " .. i .. " " .. f, function()
      pushProgram(i)
    end)
  end
end
for z = 1, Irrigation.MAX_ZONES do
  wrap("Zone " .. z .. " Name", function()
    pushZone(z)
  end)
end
wrap("Zone Gap Seconds", function()
  for i = 1, Irrigation.MAX_PROGRAMS do
    pushProgram(i)
  end
end)
wrap("Weather Mode", function()
  for i = 1, Irrigation.MAX_PROGRAMS do
    pushProgram(i)
  end
end)
for _, name in ipairs({
  "Max Run Minutes",
  "Reference ET0 mm per day",
  "Max Adjustment Percent",
  "Rain Skip mm",
  "Freeze Skip C",
  "Winter Shutdown",
  "Shutdown Max Temp C",
  "Shutdown ET0 mm",
  "Shutdown Margin C",
  "Shutdown Resume Days",
  "Shutdown From",
  "Shutdown To",
}) do
  wrap(name, pushSystem)
end
for _, name in ipairs({ "Weather Enabled", "Latitude", "Longitude" }) do
  wrap(name, pushLocation)
end

local function onModePropertyChanged()
  if not gInitialized then
    return
  end
  subscribed = subscribed or {}
  applyConfig()
  -- Drop the other mode's subscriptions.
  syncSubscriptions()
  refreshStatus()
end
OPC.Controller = onModePropertyChanged
OPC.Device_Topic = onModePropertyChanged
OPC.Weather_Mode = OPC.Weather_Mode or onModePropertyChanged

function EC.PushSettings()
  pushAll()
end

function EC.ImportSettings()
  if device.config.rev == nil then
    log:print("No settings received from the device yet")
    return
  end
  importFromDevice()
end

function EC.Skip_Zone()
  if isDevice() then
    device:skip()
  end
end

function EC.Set_Mode(tParams)
  if isDevice() then
    device:setMode(Select(tParams, "Mode") == "Off" and "off" or "auto")
  end
end

function EC.Set_Rain_Sensor(tParams)
  if isDevice() then
    device:setRainSensor(Select(tParams, "Wet") == "Yes", (num(tParams, "Hold Minutes") or 0) * 60)
  end
end
