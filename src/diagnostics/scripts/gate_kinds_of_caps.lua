-- One unit for each set of orders and toggles that a selectable unit has, a line for each: "unit cap cap".
local first = {}
for id, bp in __blueprints do
    local general = type(id) == 'string' and bp.General
    local has = bp.CategoriesHash
    if general and general.CommandCaps and has and has.SELECTABLE and not has.INSIGNIFICANTUNIT then
        local caps = {}
        for _, field in {'CommandCaps', 'ToggleCaps'} do
            for cap, on in general[field] or {} do
                if on then table.insert(caps, cap) end
            end
        end
        table.sort(caps)
        local key = table.concat(caps, ' ')
        if not first[key] or id < first[key] then first[key] = id end
    end
end
local out = {}
for key, id in first do table.insert(out, id .. ' ' .. key) end
table.sort(out)
return table.concat(out, '\n')
