-- Every toggle that some unit has, a line for each.
local seen, out = {}, {}
for id, bp in __blueprints do
    for cap, on in type(id) == 'string' and bp.General and bp.General.ToggleCaps or {} do
        if on and not seen[cap] then
            seen[cap] = true
            table.insert(out, cap)
        end
    end
end
table.sort(out)
return table.concat(out, '\n')
