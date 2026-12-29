-- Makes a unit that does not die, and keeps it in a global of that name. With `energy` its army gets that
-- much. Returns its id.
return function(name, blueprint, army, x, z, energy)
    local unit = CreateUnit(blueprint, army, x, GetSurfaceHeight(x, z), z)
    rawset(_G, name, unit)
    if not unit then return end
    unit:SetMaxHealth(4000000)
    unit:SetHealth(unit, 4000000)
    if energy then
        local brain = unit:GetAIBrain()
        brain:GiveStorage('ENERGY', energy)
        brain:GiveResource('ENERGY', energy)
    end
    return unit:GetEntityId()
end
