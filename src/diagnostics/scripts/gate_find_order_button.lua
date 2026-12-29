-- Looks for the button of an order, or of a script's order, in the orders panel. Returns whether there is
-- one, how many buttons there are, for what, and where the middle of the one is.
return function(order)
    local count, offered, button = 0, '', nil
    local grid = import('/lua/ui/game/orders.lua').controls.orderButtonGrid
    for _, columns in grid and grid._items or {} do
        for _, entry in columns do
            if entry and entry._order then
                count = count + 1
                offered = offered .. ' ' .. tostring(entry._order)
            end
            if entry and (entry._order == order or entry._script == order) then button = button or entry end
        end
    end
    if not button then return false, count, offered end
    return true, count, offered, button.Left() + button.Width() / 2, button.Top() + button.Height() / 2
end
