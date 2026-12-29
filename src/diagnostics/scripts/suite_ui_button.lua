-- A button of the game, _dg_btn, that counts its clicks in _dg_clicks.
local picture = '/textures/ui/common_btn.dds'
local button = import('/lua/maui/button.lua').Button(GetFrame(0), picture, picture, picture, picture)
button.Left:Set(100)
button.Top:Set(100)
button.Width:Set(200)
button.Height:Set(50)
button.Depth:Set(2100000)
rawset(_G, '_dg_clicks', 0)
button.OnClick = function(self, modifiers)
    rawset(_G, '_dg_clicks', rawget(_G, '_dg_clicks') + 1)
end
rawset(_G, '_dg_btn', button)
