-- Prints one line once the C# components of its object have worked: the Follower has moved it to the Player, and the Dice has
-- rolled. CI requires that line.

local Reporter = {}
Reporter.__index = Reporter

function Reporter:OnUpdate()
    if self.done then return end
    local follower = self.gameObject:GetComponent("n2samplecs.Follower")
    local dice = self.gameObject:GetComponent("n2samplecs.Dice")
    local x = self.gameObject:GetPositionable():GetPosition().x
    if follower.state == "Arrived" and math.abs(x - 0.5) < 0.001 and dice.last >= 1 and dice.last <= 6 then
        print("csharp_plugin: the follower arrived and the die rolled")
        self.done = true
    end
end

return Reporter
