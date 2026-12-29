-- The commanders that have a weapon for overcharge, "a,b,c", and the label of the first one's.
local units, label = {}
for id, bp in __blueprints do
    if bp.Weapon and bp.Categories then
        local commander = false
        for _, category in bp.Categories do
            if category == 'COMMAND' then commander = true end
        end
        for _, w in commander and bp.Weapon or {} do
            if w.OverChargeWeapon then
                table.insert(units, id)
                label = label or w.Label or '?'
                break
            end
        end
    end
end
return table.concat(units, ','), label
