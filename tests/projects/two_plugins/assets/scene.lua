-- Two native plugins in one game (docs/scripting-lua.html#native-plugins-static): the sample, samples/native-plugin, and
-- this project's n2-second. CI copies the sample to plugins/n2sample, then builds the project for the web (linked into
-- the player), Android (libraries in the APK and AAB) and iOS (linked into the app), and waits for the line
-- scripts/PluginCalls.lua logs (.github/workflows/tests.yml).
--
-- Only the web player runs this file: built with scripting, it starts from assets/scene.lua even when the project names
-- a startupScene (docs/project-modules.html). The Android and iOS players start from assets/scenes/Main.scene, which
-- also holds the sample's Mover component and the child it finds.

local PluginCalls = require("scripts.PluginCalls")

local scene = SceneManager.GetCurrentScene()
if scene == nil then
    error("scene.lua needs a loaded scene")
end

-- Fails the start when a plugin is missing or answers wrong
PluginCalls.Run()

Window.SetClearColor(Color.new(0.12, 0.13, 0.17, 1.0))

local cube = GameObject.Create("Cube")
cube:CreatePositionable()
local renderer = cube:AddComponent("CubeRenderer")
renderer:SetSize(Vector3(3.0, 3.0, 3.0))
renderer:SetColor(Color.Green)
scene:AddRootGameObject(cube)

-- Says the line again every 60 frames: a log that is attached after the start still sees it (the iOS simulator)
local reporter = GameObject.Create("PluginReporter")
reporter:AddComponent("LuaComponent"):SetScript("res://scripts/PluginReporter.lua")
scene:AddRootGameObject(reporter)
