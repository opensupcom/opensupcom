-- Who takes part in the test against aircraft: what has an anti-air weapon on land, every aircraft with its
-- speed, and how many ships are left out, because not every map has water in a good place.
local shooters, aircraft, ships = {}, {}, 0
for id, bp in __blueprints do
    if bp.Categories then
        local has = {}
        for _, category in bp.Categories do has[category] = true end
        if bp.Weapon then
            local anti_air = false
            for _, weapon in bp.Weapon do
                if weapon.WeaponCategory == 'Anti Air' then anti_air = true end
            end
            if anti_air and (has.LAND or has.STRUCTURE) and not has.AIR then
                table.insert(shooters, id)
            elseif anti_air and has.NAVAL then
                ships = ships + 1
            end
        end
        if has.AIR and has.MOBILE and bp.Air and bp.Air.MaxAirspeed then
            table.insert(aircraft, id .. '=' .. bp.Air.MaxAirspeed)
        end
    end
end
return table.concat(shooters, ';'), table.concat(aircraft, ';'), ships
