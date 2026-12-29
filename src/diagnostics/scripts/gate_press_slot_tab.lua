-- Presses the tab of a slot in the construction panel.
return function(slot)
    for _, tab in import('/lua/ui/game/construction.lua').controls.tabs do
        if tab.ID == slot then tab:SetCheck(true) end
    end
end
