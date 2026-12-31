-- A game with one script that is much too slow, for trying the profiler (docs/profiler.html#example):
--
--   n2build profile --project samples/profiler
--
-- names the script and its callback. fixed/ holds that script made fast, for n2build profile compare.

local scene = SceneManager.GetCurrentScene()
Window.SetClearColor(Color.new(0.05, 0.07, 0.12, 1.0))

local camera = Camera.Main()
if camera ~= nil then
    camera:SetPosition(Vector3(0, 0, 40))
end

for index = 1, 240 do
    local drone = GameObject.Create("Drone " .. index)
    drone:CreatePositionable()
    local cube = drone:AddComponent("CubeRenderer")
    cube:SetSize(Vector3(0.4, 0.4, 0.4))
    cube:SetColor(Color.Green)
    drone:AddComponent("LuaComponent"):SetScript("res://scripts/Drone.lua")
    scene:AddRootGameObject(drone)
end

local radar = GameObject.Create("Radar")
radar:AddComponent("LuaComponent"):SetScript("res://scripts/Radar.lua")
scene:AddRootGameObject(radar)
