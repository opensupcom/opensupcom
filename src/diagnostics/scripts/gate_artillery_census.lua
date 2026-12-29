-- Finds the artillery of the higher tiers, with what counts of its weapon of the longest range, and an
-- unarmed building with as much health as possible to shoot at. Both are kept in globals.
__osc_arty = {}
__osc_dummy = nil
local most_health = 0
for id, bp in __blueprints do
    local has = {}
    for _, category in (bp.Categories or {}) do has[category] = true end
    local health = (bp.Defense and bp.Defense.MaxHealth) or 0
    local weapons, best = 0, {range = 0, dmg = 0, minr = 0, frand = 0, dradius = 0}
    for _, w in (bp.Weapon or {}) do
        if w.Label ~= 'DeathWeapon' and (w.Damage or 0) > 0 then
            weapons = weapons + 1
            if (w.MaxRadius or 0) > best.range then
                best = {
                    range = w.MaxRadius, dmg = w.Damage, minr = w.MinRadius or 0,
                    frand = w.FiringRandomness or 0, dradius = w.DamageRadius or 0,
                }
            end
        end
    end
    local tier = has.EXPERIMENTAL and 'EXP' or has.TECH3 and 'T3' or has.TECH2 and 'T2'
    if has.ARTILLERY and weapons > 0 and best.range > 0 and tier then
        table.insert(__osc_arty, {
            id = bp.BlueprintId, unit = id, tier = tier, hp = health,
            range = best.range, dmg = best.dmg, minr = best.minr, frand = best.frand, dradius = best.dradius,
            sizeX = bp.SizeX or 1, sizeY = bp.SizeY or 1, sizeZ = bp.SizeZ or 1,
            mobile = has.MOBILE and true or false,
        })
    end
    if has.STRUCTURE and weapons == 0 and health > most_health and not has.WALL then
        most_health = health
        __osc_dummy = bp.BlueprintId
    end
end
