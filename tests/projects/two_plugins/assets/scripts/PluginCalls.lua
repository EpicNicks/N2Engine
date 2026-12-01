-- Calls a function of each plugin over a buffer of this script's, checks both answers and logs them in one line.
-- A table: require gives an empty one for a module that returns anything else.

local PluginCalls = {}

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

    local line = string.format("two_plugins: n2sample.sum=%.1f n2-second.sum=%d", fromSample, fromSecond)
    print(line)     -- the web player's console
    Debug.Log(line) -- the Android and iOS players' system logs
end

return PluginCalls
