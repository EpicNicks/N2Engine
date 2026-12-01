-- Calls the plugins again every 60 frames (assets/scene.lua says why).

local PluginCalls = require("scripts.PluginCalls")

local PluginReporter = {}
PluginReporter.__index = PluginReporter

function PluginReporter:OnUpdate()
    self.frames = (self.frames or 0) + 1
    if self.frames % 60 == 0 then
        PluginCalls.Run()
    end
end

return PluginReporter
