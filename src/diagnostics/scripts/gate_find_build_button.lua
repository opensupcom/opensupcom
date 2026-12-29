-- Looks for the button of a unit in the build panel. Returns whether there is one, how many buttons there
-- are, for what, and where the middle of the one is.
return function(blueprint)
    local count, offered, button = 0, '', nil
    for _, entry in import('/lua/ui/game/construction.lua').controls.choices.Items do
        if entry.Data and entry.Data.type == 'item' then
            count = count + 1
            offered = offered .. ' ' .. tostring(entry.Data.id)
            if entry.Data.id == blueprint then button = entry end
        end
    end
    if not button then return false, count, offered end
    return true, count, offered, button.Left() + button.Width() / 2, button.Top() + button.Height() / 2
end
