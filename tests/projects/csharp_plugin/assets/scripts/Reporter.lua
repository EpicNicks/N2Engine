-- Prints one line once the C# components of its object have worked: the Follower has moved it to the Player, and the Dice has
-- rolled. CI requires that line.

local Reporter = {}
Reporter.__index = Reporter

local DONE = "csharp_plugin: the follower arrived and the die rolled"

function Reporter:OnUpdate()
    self.frames = (self.frames or 0) + 1
    if self.done then
        -- Again now and then: a log that is attached after the start sees it too (the iOS simulator)
        if self.frames % 60 == 0 then Debug.Log(DONE) end
        return
    end
    local follower = self.gameObject:GetComponent("n2samplecs.Follower")
    local dice = self.gameObject:GetComponent("n2samplecs.Dice")
    local x = self.gameObject:GetPositionable():GetPosition().x
    if follower.state == "Arrived" and math.abs(x - 0.5) < 0.001 and dice.last >= 1 and dice.last <= 6 then
        print(DONE)     -- the web player's console
        Debug.Log(DONE) -- the Android and iOS players' system logs
        self.done = true
    end
end

return Reporter
