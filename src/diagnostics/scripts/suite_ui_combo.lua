-- A list of the game with three entries, in __combo_test. In front of the menu, so that clicks reach
-- it.
local combo = import('/lua/ui/controls/combo.lua').Combo(GetFrame(0), 12, 10, false)
combo.Left:Set(100)
combo.Top:Set(100)
combo.Width:Set(200)
combo.Depth:Set(GetFrame(0):GetTopmostDepth() + 10)
combo:AddItems({'Alpha', 'Beta', 'Gamma'}, 1)
combo.OnClick = function(self, index, text)
    rawset(_G, '__combo_click_index', index)
    rawset(_G, '__combo_click_text', text)
end
combo.OnOverItem = function(self, index, text)
    rawset(_G, '__combo_over_index', index)
end
rawset(_G, '__combo_test', combo)
