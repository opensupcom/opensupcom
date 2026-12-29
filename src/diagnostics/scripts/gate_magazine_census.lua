-- The weapons with a magazine, as "unit|number|label|nuke|fires by itself" with 1 and 0; the units that have
-- weapons and none with a magazine; and how many weapons there are, with a magazine, and firing by themselves.
local magazines, plain = {}, {}
local total, counted, automatic = 0, 0, 0
for id, bp in __blueprints do
    if bp.Weapon then
        local number, any = 0, false
        for _, w in bp.Weapon do
            total = total + 1
            if w.CountedProjectile then
                any = true
                counted = counted + 1
                local by_itself = not w.ManualFire and not w.FireOnDeath
                    and (w.Damage or 0) > 0 and (w.MaxRadius or 0) > 0
                if by_itself then automatic = automatic + 1 end
                table.insert(magazines, id .. '|' .. number .. '|' .. (w.Label or '?') .. '|' ..
                    (w.NukeWeapon and 1 or 0) .. '|' .. (by_itself and 1 or 0))
            end
            number = number + 1
        end
        if number > 0 and not any then table.insert(plain, id) end
    end
end
return table.concat(magazines, ';'), table.concat(plain, ';'), total, counted, automatic
