-- Logs which gamepads there are and what is done with the first one, for scripts/android-gamepad-check.sh; and the
-- window's size when it changes, for scripts/android-api36-check.sh.

local ReportGamepad = {}
ReportGamepad.__index = ReportGamepad

local function report(what)
    Debug.Log("android_gamepad: " .. what)
end

function ReportGamepad:OnAttach()
    self.pad = Input.CreateActionMap("Pad", {
        South = { { type = "GamepadButton", button = "South" } },
        Any = { { type = "GamepadButton", button = "North", gamepadId = "any" } },
        DpadLeft = { { type = "GamepadButton", button = "DpadLeft" } },
        RightX = { { type = "GamepadAxis", axis = "RightX" } },
        RightTrigger = { { type = "GamepadAxis", axis = "RightTrigger" } },
    })
    Input.LoadActionMap("Pad")
    self.gamepads = "none"
    self.done = {}
end

function ReportGamepad:Once(what, isSo)
    if isSo and not self.done[what] then
        self.done[what] = true
        report(what)
    end
end

function ReportGamepad:OnUpdate()
    local window = string.format("window %dx%d", Window.GetWidth(), Window.GetHeight())
    if window ~= self.window then
        self.window = window
        report(window)
    end
    local names = {}
    for _, gamepad in ipairs(Input.GetConnectedGamepads()) do
        names[#names + 1] = string.format("%d %s %s", gamepad.id, gamepad.name, gamepad.type)
    end
    local gamepads = #names == 0 and "none" or table.concat(names, ", ")
    if gamepads ~= self.gamepads then
        self.gamepads = gamepads
        report("gamepads: " .. gamepads)
    end
    self:Once("ready", true) -- after the first look at the gamepads
    if self.pad.South:WasStarted() then
        report("South")
        report("rumble " .. tostring(Input.SetGamepadRumble(0.5, 1, 0.2)))
    end
    self:Once("North on the one used last", self.pad.Any:WasStarted())
    self:Once("DpadLeft", self.pad.DpadLeft:GetBoolValue())
    self:Once("RightX", self.pad.RightX:GetFloatValue() > 0.9)
    self:Once("RightTrigger", self.pad.RightTrigger:GetFloatValue() > 0.9)
end

return ReportGamepad
