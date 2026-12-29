-- Takes a building of the first tier in hand as a click on the panel does. Returns its blueprint.
local unit = GetSelectedUnits()[1]
local _, _, buildable = GetUnitCommandData({unit})
local units = EntityCategoryFilterDown(
    categories.TECH1 - categories.CONSTRUCTIONSORTDOWN, EntityCategoryGetUnitList(buildable))
assert(units[1], 'need a T1 buildable to start build mode')
import('/lua/ui/game/commandmode.lua').StartCommandMode('build', { name = units[1] })
return units[1]
