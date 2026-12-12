-- Load a bundled driver.lua (no src/ or vendor/ on the path) under the C4 shim
-- and start it, to prove the bundle carries everything it needs.
local dir = arg[1]
require("c4_shim")
local xml = assert(io.open(dir .. "/driver.xml")):read("*a")
for block in xml:gmatch("<property>(.-)</property>") do
  Properties[block:match("<name>(.-)</name>")] = block:match("<default>(.-)</default>") or ""
end
local real = C4.GetDriverConfigInfo
C4.GetDriverConfigInfo = function(c4, section)
  if section == "minimum_os_version" then
    return "3.3.0"
  end
  return real(c4, section)
end
dofile(dir .. "/driver.lua")
OnDriverInit()
OnDriverLateInit()
print("smoke: bundled driver started, status: " .. tostring(Properties["Driver Status"]))
