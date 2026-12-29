-- Makes a launcher for missiles that builds none by itself. With `range` it gets one missile and an enemy so
-- far away, and neither of the two can die, or it would look as if it had not fired.
return function(blueprint, x, z, range)
    local health = range and 4000000
    __osc_mu = CreateUnit(blueprint, 1, x, GetSurfaceHeight(x, z), z)
    if not __osc_mu then return end
    __osc_mu:SetAutoMode(false)
    if health then __osc_mu:SetMaxHealth(health) end
    __osc_mu:SetHealth(__osc_mu, health or __osc_mu:GetMaxHealth())
    local brain = __osc_mu:GetAIBrain()
    brain:GiveStorage('ENERGY', 1000000)
    brain:GiveResource('ENERGY', 1000000)
    if range then
        __osc_mu:GiveTacticalSiloAmmo(1)
        __osc_mt = CreateUnit('uel0201', 2, x + range, GetSurfaceHeight(x + range, z), z)
        if not __osc_mt then return end
        __osc_mt:SetMaxHealth(health)
        __osc_mt:SetHealth(__osc_mt, health)
    end
    return __osc_mu:GetEntityId()
end
