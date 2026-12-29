-- Shows the orders of the selected units as the shipped interface does. The panel is hidden by Mini(true)
-- when nothing is selected. Returns how many units are selected, and how many orders and toggles they have.
local orders = import('/lua/ui/game/orders.lua')
local selected = GetSelectedUnits()
orders.Expand()
local available, toggles = GetUnitCommandData(selected)
orders.SetAvailableOrders(available, toggles, selected)
return (selected and table.getn(selected)) or -1, table.getn(available), table.getn(toggles)
