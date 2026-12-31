-- Counts the pairs of drones that are close to each other. The slow script of this sample: it looks at every pair, and makes
-- a table for each, every frame.
local Fleet = require("scripts.Fleet")

local NEAR = 1.0

local Radar = {}
Radar.__index = Radar

function Radar:OnUpdate()
    local near = 0
    for a = 1, Fleet.count do
        for b = a + 1, Fleet.count do
            local offset = { x = Fleet.x[a] - Fleet.x[b], y = Fleet.y[a] - Fleet.y[b] }
            if math.sqrt(offset.x * offset.x + offset.y * offset.y) < NEAR then
                near = near + 1
            end
        end
    end
    Profiler.Counter("Pairs near", near)
end

return Radar
