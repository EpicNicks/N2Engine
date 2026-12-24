-- Makes a flock whose entities have the C# sample's entity component, and prints one line once its system has turned them all. CI
-- requires that line here, and in the packaged desktop game, where the system runs on the engine's worker threads
-- (scripts/native-plugin-package-check.mjs).

local Flock = {}
Flock.__index = Flock

local COUNT = 20000
local SPEED = 2.0

function Flock:OnAttach()
    local crowd = self.gameObject:AddComponent("Crowd")
    crowd:SetStartCount(COUNT)
    crowd:SetMaxCount(COUNT)
    crowd:SetSize(Vector2(0.1, 0.1))
    crowd:SetVelocity(Vector3(SPEED, 0.0, 0.0))
    crowd:SetComponents("n2samplecs.Circling")
    crowd:SetComponent("n2samplecs.Circling", { turn = 3.0 })
end

function Flock:OnUpdate()
    if self.done then return end
    local birds = Entities.All("n2samplecs.Circling")
    if #birds == 0 then return end
    local first = Entities.Get(birds[1], "Velocity")
    if first.z == 0.0 then return end -- no fixed tick yet
    assert(#birds == COUNT, "the flock has " .. #birds)
    assert(math.abs(first.x * first.x + first.z * first.z - SPEED * SPEED) < 0.001, "the flock changed its speed")
    -- All started alike, so they still fly alike, whichever thread turned them
    for i = 1, COUNT, 7 do
        local velocity = Entities.Get(birds[i], "Velocity")
        assert(velocity.x == first.x and velocity.z == first.z, "bird " .. i .. " flies another way")
    end
    print("csharp_plugin: the flock turned")
    self.done = true
end

return Flock
