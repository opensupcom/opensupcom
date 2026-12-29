-- Builds the game's menu and keeps the entry with that label in a global. By its label, because the order
-- of the entries may change.
return function(label)
    local tabs = import('/lua/ui/game/tabs.lua')
    tabs.BuildContent('main')
    local content = tabs.controls.contentGroup
    assert(content and content.Buttons, 'menu content group must build')
    local wanted, found = LOC(label), nil
    for _, button in content.Buttons do
        if button.label:GetText() == wanted then found = button end
    end
    assert(found, 'no "' .. tostring(wanted) .. '" item in the menu')
    rawset(_G, '__t10_item', found)
end
