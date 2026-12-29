-- The first unit by name that has an order and can be selected.
return function(cap)
    local found = {}
    for id, bp in __blueprints do
        local has = type(id) == 'string' and bp.General and bp.CategoriesHash
        if has and has.SELECTABLE and not has.INSIGNIFICANTUNIT
           and bp.General.CommandCaps and bp.General.CommandCaps[cap] then
            table.insert(found, id)
        end
    end
    table.sort(found)
    return found[1] or ''
end
