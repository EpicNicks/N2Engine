-- Shows the made-up SDK's advertisement and logs what came back: the line CI's simulator waits for
-- (.github/workflows/tests.yml, the apple job). Again and again, since a log stream can start late.

local Ads = {}
Ads.__index = Ads

function Ads:OnAttach()
    self.ads = Plugins.Get("n2-ads")
    assert(self.ads, "the plugin n2-ads is not loaded")
    self.ads:On("closed", function(data)
        Debug.Log("ios_sdk: the advertisement closed: " .. data)
        self.frames = 0
    end)
end

function Ads:OnUpdate()
    self.ads.frame()
    self.frames = (self.frames or 0) + 1
    if self.frames == 60 then
        self.ads.show()
    end
end

return Ads
