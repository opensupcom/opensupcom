-- The weapons that a unit's script does not name in its class: how many there are, and the first three, each
-- as "unit|label".
local found = {}
for id, bp in __blueprints do
    if bp.Weapon and bp.Source then
        local base = string.gsub(bp.Source, '_[^_/]*$', '')
        local ran, module = pcall(import, base .. '_script.lua')
        local class = ran and type(module) == 'table' and rawget(module, 'TypeClass')
        if type(class) == 'table' then
            for _, w in bp.Weapon do
                if w.Label and not (class.Weapons and rawget(class.Weapons, w.Label)) then
                    table.insert(found, id .. '|' .. w.Label)
                end
            end
        end
    end
end
table.sort(found)
return table.getn(found), found[1], found[2], found[3]
