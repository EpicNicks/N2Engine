-- Logs the window's shape when it changes and the back button, for scripts/android-api36-check.sh.

local ReportWindow = {}
ReportWindow.__index = ReportWindow

function ReportWindow:OnUpdate()
    local width, height = Window.GetWidth(), Window.GetHeight()
    if width ~= self.width or height ~= self.height then
        self.width, self.height = width, height
        Debug.Log(string.format("android_window: %s %dx%d", width > height and "landscape" or "portrait", width, height))
    end
    if Input.GetKeyDown("Escape") then
        self.backs = (self.backs or 0) + 1
        Debug.Log("android_window: back " .. self.backs)
    end
end

return ReportWindow
