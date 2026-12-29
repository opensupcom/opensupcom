-- Makes a unit that stands on the ground, or on the water, and returns its id. It is kept in a global of
-- that name for the scripts that follow. With `stock` its army gets that much mass and energy.
return function(name, blueprint, army, x, z, stock)
    local unit = CreateUnit(blueprint, army, x, GetSurfaceHeight(x, z), z)
    rawset(_G, name, unit)
    if not unit then return end
    unit:SetHealth(unit, unit:GetMaxHealth())
    if stock then
        local brain = unit:GetAIBrain()
        for _, resource in {'MASS', 'ENERGY'} do
            brain:GiveStorage(resource, stock)
            brain:GiveResource(resource, stock)
        end
    end
    return unit:GetEntityId()
end
