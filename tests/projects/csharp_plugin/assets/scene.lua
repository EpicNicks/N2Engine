-- A native plugin written in C# in a game (docs/scripting-lua.html#native-csharp): the sample, samples/csharp-plugin, which CI
-- copies to plugins/n2samplecs before it builds this project for the web (.github/workflows/tests.yml). Fails the start when
-- the plugin is missing; scripts/Reporter.lua then waits for its components to do their work.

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
