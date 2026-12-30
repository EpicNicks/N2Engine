-- Shows the made-up SDK's advertisement once and logs what came back: the line CI's emulator waits for
-- (.github/workflows/tests.yml, the android job).

local Ads = {}
Ads.__index = Ads

function Ads:OnAttach()
    self.ads = Plugins.Get("n2-ads")
    assert(self.ads, "the plugin n2-ads is not loaded")
    self.ads:On("closed", function(data)
        Debug.Log("android_sdk: the advertisement closed: " .. data)
    end)
end

function Ads:OnUpdate()
    self.ads.frame()
    self.frames = (self.frames or 0) + 1
    if self.frames == 10 then
        self.ads.show()
    end
end

return Ads
