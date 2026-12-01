-- Calls the plugins on the first frame and again every 60 frames: a log that is attached after the start still sees the
-- line (the iOS simulator). In the startup scene (assets/scenes/Main.scene) it also says what the Mover did, as soon as
-- it has done it and again every 60 frames.

local PluginCalls = require("scripts.PluginCalls")

local PluginReporter = {}
PluginReporter.__index = PluginReporter

function PluginReporter:OnUpdate()
    self.frames = (self.frames or 0) + 1
    if self.frames == 1 then
        Window.SetClearColor(Color.new(0.12, 0.13, 0.17, 1.0))
    end
    if self.frames == 1 or self.frames % 60 == 0 then
        PluginCalls.Run()
    end
    if (not self.moverSeen and self.frames <= 600) or self.frames % 60 == 0 then
        self.moverSeen = PluginCalls.CheckMover() or self.moverSeen
    end
end

return PluginReporter
