-- Calls a function of each plugin over a buffer of this script's, checks both answers and logs them in one line; and,
-- in the scene that has one (assets/scenes/Main.scene), checks what the sample's Mover component did through the world
-- table: moved its object and lifted the child it found.
-- A table: require gives an empty one for a module that returns anything else.

local PluginCalls = {}

local function say(line)
    print(line)     -- the web player's console
    Debug.Log(line) -- the Android and iOS players' system logs
end

function PluginCalls.Run()
    local sample = Plugins.Get("n2sample")
    local second = Plugins.Get("n2-second")
    assert(sample, "the plugin n2sample is not loaded")
    assert(second, "the plugin n2-second is not loaded")

    local floats = Buffer.New("f32", 100)
    floats:Fill(2.5)
    local integers = Buffer.New("i32", 10)
    for i = 1, #integers do
        integers:Set(i, i)
    end

    -- Both plugins call their function "sum": each table has its own plugin's
    local fromSample = sample.sum(floats)
    local fromSecond = second.sum(integers)
    assert(fromSample == 250.0, "n2sample.sum gave " .. tostring(fromSample))
    assert(fromSecond == 55, "n2-second.sum gave " .. tostring(fromSecond))

    say(string.format("two_plugins: n2sample.sum=%.1f n2-second.sum=%d", fromSample, fromSecond))
end

-- True once the scene's Mover has moved along x and lifted its Marker to y = 2, which it then logs; false while it has
-- not yet; nil in a scene without a Mover (the web player's, which starts from assets/scene.lua)
function PluginCalls.CheckMover()
    local scene = SceneManager.GetCurrentScene()
    local mover = scene and scene:FindGameObject("Mover")
    if mover == nil then
        return nil
    end
    local marker = mover:FindChild("Marker")
    assert(marker, "the Mover has no Marker child")
    local x = mover:GetPositionable():GetLocalPosition().x
    local y = marker:GetPositionable():GetLocalPosition().y
    if not (x > 0 and y == 2.0) then
        return false
    end
    say(string.format("two_plugins: n2sample.Mover moved its object and lifted Marker to y=%.1f", y))
    return true
end

return PluginCalls
