-- The selectable units that have an order ('CommandCaps') or a toggle ('ToggleCaps') and keep the shipped
-- behaviour of its button, those with the fewest buttons first, so that it is sure of a place.
return function(field, cap)
    local found = {}
    for id, bp in __blueprints do
        local general = type(id) == 'string' and bp.General
        local has = bp.CategoriesHash
        if general and has and has.SELECTABLE and not has.INSIGNIFICANTUNIT and general[field]
           and general[field][cap] then
            local override = general.OrderOverrides and general.OrderOverrides[cap]
            if override == nil or override and not override.behavior then
                local count = 0
                for _, name in {'CommandCaps', 'ToggleCaps'} do
                    for _, on in general[name] or {} do
                        if on then count = count + 1 end
                    end
                end
                table.insert(found, string.format('%03d ', count) .. id)
            end
        end
    end
    table.sort(found)
    for i, line in found do found[i] = string.sub(line, 5) end
    return table.concat(found, '\n')
end
