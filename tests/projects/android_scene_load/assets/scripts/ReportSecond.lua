-- The line CI's emulator smoke test waits for (.github/workflows/tests.yml, the android job).

local ReportSecond = {}
ReportSecond.__index = ReportSecond

function ReportSecond:OnAttach()
    Debug.Log("android_scene_load: the second scene is running")
end

return ReportSecond
