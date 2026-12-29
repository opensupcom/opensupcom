-- A unit that fires a beam at an unarmed building, both chosen from the blueprints. A beam weapon is one
-- with BeamCollisionDelay and BeamLifetime. No commanders, whose beams do not fire by themselves.
local function has_category(blueprint, wanted)
    for _, category in pairs(blueprint.Categories or {}) do
        if category == wanted then
            return true
        end
    end
    return false
end

-- The strongest beam, and the building with the most health.
local function choose()
    local shooter, target
    local damage, reach, health = 0, 20, 0
    for id, blueprint in pairs(__blueprints) do
        local commander = has_category(blueprint, 'COMMAND') or has_category(blueprint, 'SUBCOMMANDER')
        local armed = false
        for _, weapon in pairs(blueprint.Weapon or {}) do
            local hurts = weapon.Damage or 0
            armed = armed or hurts > 0 and weapon.Label ~= 'DeathWeapon'
            if weapon.BeamCollisionDelay and weapon.BeamLifetime and hurts > damage and not commander then
                shooter, damage = id, hurts
                reach = weapon.MaximumBeamLength or weapon.MaxRadius or 20
            end
        end
        local has = blueprint.Defense and blueprint.Defense.MaxHealth or 0
        if has_category(blueprint, 'STRUCTURE') and not armed and has > health then
            target, health = id, has
        end
    end
    return shooter, target, reach
end

local function create(blueprint, army, x, z)
    local unit = CreateUnit(blueprint, army, x, GetSurfaceHeight(x, z), z)
    unit:SetHealth(unit, unit:GetMaxHealth())
    return unit
end

return function(x, z)
    local shooter, target, reach = choose()
    if not shooter or not target then
        return 'none'
    end
    local distance = math.max(5, math.min(14, reach * 0.5))
    local from = create(shooter, 1, x - distance * 0.5, z)
    IssueAttack({from}, create(target, 2, x + distance * 0.5, z))
    return shooter .. ' vs ' .. target .. ' at ' .. distance
end
