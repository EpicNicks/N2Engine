-- Flies in a circle of its own
local Fleet = require("scripts.Fleet")

local Drone = {}
Drone.__index = Drone

function Drone:OnAttach()
    Fleet.count = Fleet.count + 1
    self.index = Fleet.count
    self.angle = self.index * 2.4
    self.radius = 1 + (self.index * 0.61) % 14
    self.speed = 0.2 + (self.index % 5) * 0.1
    self.positionable = self.gameObject:GetPositionable()
end

function Drone:OnUpdate()
    self.angle = self.angle + Time.deltaTime * self.speed
    local x, y = math.cos(self.angle) * self.radius, math.sin(self.angle) * self.radius
    Fleet.x[self.index], Fleet.y[self.index] = x, y
    self.positionable:SetPosition(Vector3(x, y, 0))
end

return Drone
