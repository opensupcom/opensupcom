-- The first building by name that can be told to build missiles of that kind.
return function(cap)
    local found = {}
    for id, bp in __blueprints do
        local has = type(id) == 'string' and bp.CategoriesHash
        if has and has.STRUCTURE and has.SELECTABLE and bp.General.CommandCaps[cap] then
            table.insert(found, id)
        end
    end
    table.sort(found)
    return found[1] or ''
end
