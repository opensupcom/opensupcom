-- Where the middle of a unit's picture is in a row of the construction panel; nothing if it is not shown.
return function(row, id)
    for _, button in import('/lua/ui/game/construction.lua').controls[row].Items do
        if button.Data and button.Data.id == id and not button:IsHidden() then
            return button.Left() + button.Width() / 2, button.Top() + button.Height() / 2
        end
    end
end
