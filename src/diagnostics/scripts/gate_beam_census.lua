-- Finds the weapons with a beam that lasts, and an unarmed building with as much health as possible to
-- shoot at. Both are kept in globals; returns how many weapons there are.
__osc_beams = {}
__osc_bdummy = nil
local most_health = 0
for id, bp in __blueprints do
    local has = {}
    for _, category in (bp.Categories or {}) do has[category] = true end
    local armed = false
    for _, w in (bp.Weapon or {}) do
        -- No commanders: the beam with the most damage is one that url0001 does not fire by itself.
        if w.BeamCollisionDelay and w.BeamLifetime and (w.Damage or 0) > 0
           and not has.COMMAND and not has.SUBCOMMANDER then
            table.insert(__osc_beams, {
                unit = id, id = bp.BlueprintId, dmg = w.Damage, delay = w.BeamCollisionDelay,
                len = w.MaximumBeamLength or w.MaxRadius or 0,
            })
        end
        if w.Label ~= 'DeathWeapon' and (w.Damage or 0) > 0 then armed = true end
    end
    local health = (bp.Defense and bp.Defense.MaxHealth) or 0
    if has.STRUCTURE and not armed and health > most_health then
        most_health = health
        __osc_bdummy = id
    end
end
return table.getn(__osc_beams)
