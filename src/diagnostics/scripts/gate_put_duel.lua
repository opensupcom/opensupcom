-- Makes a unit of the first army and `range` behind it an enemy, so that a turret has the longest way to
-- turn. Neither can die and nothing is short. Both are kept in globals of these names; returns their ids.
return function(shooter_name, shooter, target_name, target, x, z, range)
    local function put(name, blueprint, army, z)
        local unit = CreateUnit(blueprint, army, x, GetSurfaceHeight(x, z), z)
        rawset(_G, name, unit)
        if unit then
            unit:SetMaxHealth(4000000)
            unit:SetHealth(unit, 4000000)
        end
        return unit
    end
    local first = put(shooter_name, shooter, 1, z)
    if not first then return 'no shooter' end
    local brain = first:GetAIBrain()
    for _, resource in {'ENERGY', 'MASS'} do
        brain:GiveStorage(resource, 1000000)
        brain:GiveResource(resource, 1000000)
    end
    local second = put(target_name, target, 2, z - range)
    if not second then return 'no target' end
    return first:GetEntityId(), second:GetEntityId()
end
