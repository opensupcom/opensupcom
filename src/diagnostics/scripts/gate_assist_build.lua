-- Has the builder put up a factory, with enough mass and energy, or helping it would not be quicker.
return function(id, x, z)
    local builder = GetEntityById(id)
    if not builder then return end
    local brain = GetArmyBrain(builder:GetArmy() + 1)
    if brain and brain.GiveResource then
        brain:GiveResource('MASS', 100000)
        brain:GiveResource('ENERGY', 100000)
    end
    IssueBuildMobile({builder}, {x, GetSurfaceHeight(x, z), z}, 'ueb0101', {})
end
