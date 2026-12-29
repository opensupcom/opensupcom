-- Counts the calls of OnClick on the pictures of the construction panel, on those there are and on those it
-- makes later.
rawset(_G, '__clicks', 0)
local function count(button)
    local shipped = button.OnClick
    button.OnClick = function(self, modifiers)
        __clicks = __clicks + 1
        return shipped(self, modifiers)
    end
end
for _, name in {'choices', 'secondaryChoices'} do
    local grid = import('/lua/ui/game/construction.lua').controls[name]
    local shipped = grid.CreateElement
    grid.CreateElement = function()
        local button = shipped()
        count(button)
        return button
    end
    for _, button in grid.Items do count(button) end
end
