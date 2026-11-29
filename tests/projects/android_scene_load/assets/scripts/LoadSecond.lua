-- On the first update, loads the project's other scene by name: it is reachable only when the player registered it.

local LoadSecond = {}
LoadSecond.__index = LoadSecond

function LoadSecond:OnUpdate()
    if not self.asked then
        self.asked = true
        SceneManager.LoadScene("Second")
    end
end

return LoadSecond
