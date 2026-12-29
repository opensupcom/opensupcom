-- Controls whose callbacks are defined on a class and not on the control: each counts its calls in
-- __m4.
local Group = import('/lua/maui/group.lua').Group
local Dragger = import('/lua/maui/dragger.lua').Dragger
local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local UIUtil = import('/lua/ui/uiutil.lua')
local calls = {ticks = 0, moves = 0, release = 0, cancel = 0, stop = 0}
rawset(_G, '__m4', calls)

local Ticker = Class(Group) {
    OnFrame = function(self, seconds)
        calls.ticks = calls.ticks + 1
    end,
}
calls.ticker = Ticker(GetFrame(0))
calls.ticker.Left:Set(0)
calls.ticker.Top:Set(0)
calls.ticker.Width:Set(1)
calls.ticker.Height:Set(1)
calls.ticker:SetNeedsFrameUpdate(true)

calls.Drag = Class(Dragger) {
    OnMove = function(self, x, y)
        calls.moves = calls.moves + 1
    end,
    OnRelease = function(self, x, y)
        calls.release = calls.release + 1
    end,
    OnCancel = function(self)
        calls.cancel = calls.cancel + 1
    end,
}

local Film = Class(Bitmap) {
    OnAnimationStopped = function(self)
        calls.stop = calls.stop + 1
    end,
}
local picture = UIUtil.UIFile('/icons/units/uel0001_icon.dds')
calls.film = Film(GetFrame(0))
calls.film:SetTexture({picture, picture})
calls.film:Play()
calls.film:Stop()
PostDragger(GetFrame(0), 1, calls.Drag())
