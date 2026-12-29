-- Full health for a unit, of `health` points if that is given, and a million of mass and energy
-- for its army.
return function(id, health)
    local unit = GetEntityById(id)
    if health then
        unit:SetMaxHealth(health)
    end
    unit:SetHealth(unit, unit:GetMaxHealth())
    local brain = unit:GetAIBrain()
    brain:GiveStorage('MASS', 1000000)
    brain:GiveResource('MASS', 1000000)
    brain:GiveStorage('ENERGY', 1000000)
    brain:GiveResource('ENERGY', 1000000)
end
