-- The first unit by name of a category that a player can select, without engineers and commanders if told so.
return function(expression, no_engineers)
    local ids = EntityCategoryGetUnitList(ParseEntityCategory(expression))
    table.sort(ids)
    for _, id in ids do
        local has = __blueprints[id].CategoriesHash or {}
        if has.SELECTABLE and not has.INSIGNIFICANTUNIT
           and not (no_engineers and (has.ENGINEER or has.COMMAND)) then
            return id
        end
    end
    return ''
end
