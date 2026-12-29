-- How many of a unit the panel says are ordered.
return function(id)
    local count = 0
    for _, button in import('/lua/ui/game/construction.lua').controls.secondaryChoices.Items do
        if button.Data and button.Data.id == id and not button:IsHidden() then
            count = count + (tonumber(button.Count:GetText()) or 1)
        end
    end
    return count
end
