-- The units that can be ordered to fire a missile, as the interface asks for it (General.CommandCaps):
-- "unit|nuke or tac|number|label|damage|number of weapons" for the first weapon of that kind.
local rows = {}
for id, bp in __blueprints do
    local caps = bp.General and bp.General.CommandCaps
    if caps and bp.Weapon then
        local found, count = {}, 0
        for _, w in bp.Weapon do
            local kind = w.NukeWeapon and 'nuke' or 'tac'
            if w.CountedProjectile and not found[kind] then
                found[kind] = count .. '|' .. (w.Label or '?') .. '|' .. (w.Damage or 0)
            end
            count = count + 1
        end
        for cap, kind in {RULEUCC_Nuke = 'nuke', RULEUCC_Tactical = 'tac'} do
            if caps[cap] then
                table.insert(rows, id .. '|' .. kind .. '|' .. (found[kind] or '-1|-|0') .. '|' .. count)
            end
        end
    end
end
return table.concat(rows, ';')
