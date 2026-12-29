-- What the build panel offers the unit in that global, by name and as construction.lua asks for it. Only
-- units of the category `within`, if there is one, and only upgrades of `upgrade_of`, if that is given.
return function(global, within, upgrade_of)
    local unit = rawget(_G, global)
    if not unit then return '<no unit>' end
    local _, _, buildable = GetUnitCommandData({unit})
    if within then buildable = buildable * ParseEntityCategory(within) end
    local out = {}
    for _, id in EntityCategoryGetUnitList(buildable) do
        local general = __blueprints[id] and __blueprints[id].General
        if not upgrade_of or general and general.UpgradesFrom == upgrade_of then
            table.insert(out, id)
        end
    end
    table.sort(out)
    return table.concat(out, ',')
end
