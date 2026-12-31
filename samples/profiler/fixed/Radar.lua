-- Counts the pairs of drones that are close to each other: each drone looks only at the cells around its own, and nothing is
-- allocated once the cells are there
local Fleet = require("scripts.Fleet")

local NEAR = 1.0

local Radar = {}
Radar.__index = Radar

function Radar:OnUpdate()
    self.first = self.first or {}
    self.next = self.next or {}
    local first, next = self.first, self.next
    for cell in pairs(first) do
        first[cell] = 0
    end
    local near = 0
    for a = 1, Fleet.count do
        local x, y = Fleet.x[a], Fleet.y[a]
        local column, row = x // NEAR, y // NEAR
        for r = row - 1, row + 1 do
            for c = column - 1, column + 1 do
                local b = first[r * 1000 + c] or 0
                while b ~= 0 do
                    local dx, dy = x - Fleet.x[b], y - Fleet.y[b]
                    if dx * dx + dy * dy < NEAR * NEAR then
                        near = near + 1
                    end
                    b = next[b]
                end
            end
        end
        local cell = row * 1000 + column
        next[a] = first[cell] or 0
        first[cell] = a
    end
    Profiler.Counter("Pairs near", near)
end

return Radar
