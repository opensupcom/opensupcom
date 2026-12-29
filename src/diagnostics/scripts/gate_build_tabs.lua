-- Fills the tabs of the construction panel for the selected commander as construction.lua does, and then
-- asks of each entry where a click on it goes: a building, or a unit of NEEDMOBILEBUILD, is placed in the
-- world, anything else and every upgrade is ordered from the factory.
-- Returns how many are placed, how many are not, what the first of those is, and whether there is a
-- category NEEDMOBILEBUILD.
local unit = GetSelectedUnits()[1]
assert(unit, 'ACU must be selected')
local _, _, buildable = GetUnitCommandData({unit})
local units = EntityCategoryGetUnitList(buildable)
local count = table.getn(units)
assert(count > 0, 'buildableUnits must be non-empty')
local first_tier = table.getn(EntityCategoryFilterDown(categories.TECH1 - categories.CONSTRUCTIONSORTDOWN, units))
assert(first_tier > 0,
    'TECH1 filter must return the ACU buildables (got ' .. first_tier .. ' of ' .. count .. ')')

local own = unit:GetBlueprint()
-- UpgradesFrom has to be 'none' and not nil, or every building would count as an upgrade.
local function is_upgrade(general)
    if general.UpgradesFrom == 'none' then return false end
    return general.UpgradesFrom == own.BlueprintId
        or general.UpgradesFrom == own.General.UpgradesTo
        or general.UpgradesFromBase ~= 'none' and
            (general.UpgradesFromBase == own.BlueprintId or general.UpgradesFromBase == own.General.UpgradesFromBase)
end

local has_category = categories.NEEDMOBILEBUILD ~= nil
local placed, others, example = 0, 0, nil
for _, id in units do
    local bp = __blueprints[id]
    local motion = bp.Physics and bp.Physics.MotionType
    local upgrade = is_upgrade(bp.General)
    if not upgrade and (motion == 'RULEUMT_None' or
                        has_category and EntityCategoryContains(categories.NEEDMOBILEBUILD, id)) then
        placed = placed + 1
    else
        others = others + 1
        example = example or id .. ' MotionType=' .. tostring(motion) .. ' upgrade=' .. tostring(upgrade)
    end
end
return placed, others, example, has_category
