-- The first unit by its id that a player may select and that names no strategic icon, as most walls of
-- the missions' towns.
local least
for id, bp in __blueprints do
    if (bp.StrategicIconName or '') == '' and bp.Description and bp.Categories and
        table.find(bp.Categories, 'SELECTABLE') and table.find(bp.Categories, 'STRUCTURE') and
        (not least or id < least) then
        least = id
    end
end
return least
