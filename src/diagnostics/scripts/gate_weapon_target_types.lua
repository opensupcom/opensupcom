-- For the log: how many blueprints there are, with weapons and without, and what their weapons aim at.
local all, armed, others, types = 0, 0, 0, {}
for _, bp in __blueprints do
    all = all + 1
    if bp.Weapon then
        armed = armed + 1
        for _, w in bp.Weapon do
            if w.TargetType then types[w.TargetType] = (types[w.TargetType] or 0) + 1 end
        end
    elseif bp.Categories then
        others = others + 1
    end
end
local text = ''
for kind, count in types do text = text .. kind .. '=' .. count .. ' ' end
return 'blueprints=' .. all .. ' withWeapon=' .. armed .. ' noWeapon=' .. others .. ' targetTypes[' .. text .. ']'
