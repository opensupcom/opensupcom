-- Who takes part in the test of shots at the ground: what has a turret on land that can shoot at it, and
-- every land unit that moves, with its speed.
local shooters, targets = {}, {}
for id, bp in __blueprints do
    if bp.Categories then
        local has = {}
        for _, category in bp.Categories do has[category] = true end
        if (has.LAND or has.STRUCTURE) and not has.AIR and not has.NAVAL and bp.Weapon then
            local direct = false
            for _, w in bp.Weapon do
                -- FAF's blueprints say it in another field than vanilla's.
                if (w.WeaponCategory == 'Direct Fire' or w.RangeCategory == 'UWRC_DirectFire')
                   and w.Turreted and not w.CannotAttackGround
                   and (w.MaxRadius or 0) > 0 and (w.Damage or 0) > 0 then
                    direct = true
                end
            end
            if direct then table.insert(shooters, id) end
        end
        if has.LAND and has.MOBILE and not has.AIR and bp.Physics and (bp.Physics.MaxSpeed or 0) > 0 then
            table.insert(targets, id .. '=' .. bp.Physics.MaxSpeed)
        end
    end
end
return table.concat(shooters, ';'), table.concat(targets, ';')
