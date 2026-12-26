-- A native plugin written in C# in a game (docs/scripting-lua.html#native-csharp): the sample, samples/csharp-plugin, which CI
-- copies to plugins/n2samplecs before it builds this project for the web, Android and iOS (.github/workflows). Fails the start when
-- the plugin is missing; scripts/Reporter.lua and scripts/Flock.lua then wait for its components and its
-- entity system to do their work.

local plugin = assert(Plugins.Get("n2samplecs"), "the plugin n2samplecs is not loaded")
local floats = Buffer.New("f32", 100)
floats:Fill(2.5)
local sum = plugin.sum(floats)
assert(sum == 250.0, "n2samplecs.sum gave " .. tostring(sum))
-- A C# exception is an error of the call
local ok, message = pcall(plugin.sum, "no buffer")
assert(not ok, "n2samplecs.sum took a string")
print("csharp_plugin: refused: " .. tostring(message))

local scene = SceneManager.GetCurrentScene()

-- Something to see: scripts/web-package-smoke.mjs fails on a last frame that is black
Window.SetClearColor(Color.new(0.12, 0.13, 0.17, 1.0))
local cube = GameObject.Create("Cube")
cube:CreatePositionable()
local renderer = cube:AddComponent("CubeRenderer")
renderer:SetSize(Vector3(3.0, 3.0, 3.0))
renderer:SetColor(Color.Green)
scene:AddRootGameObject(cube)

local player = GameObject.Create("Player")
player:CreatePositionable()
player:GetPositionable():SetPosition(Vector3(1.0, 0.0, 0.0))
scene:AddRootGameObject(player)

local follower = GameObject.Create("Follower")
follower:CreatePositionable()
scene:AddRootGameObject(follower)
local follow = follower:AddComponent("n2samplecs.Follower")
follow.speed = 100
follow.stopDistance = 0.5
follower:AddComponent("n2samplecs.Dice")
follower:AddComponent("LuaComponent"):SetScript("res://scripts/Reporter.lua")

local flock = GameObject.Create("Flock")
flock:CreatePositionable()
scene:AddRootGameObject(flock)
flock:AddComponent("LuaComponent"):SetScript("res://scripts/Flock.lua")
