-- An engineer that builds something at a point, with all the mass and energy it takes.
return function(blueprint, x, z)
    local engineer = CreateUnit('uel0105', 1, x + 12, GetSurfaceHeight(x + 12, z + 12), z + 12, 0, 0, 0)
    if not engineer then
        return 'noengineer'
    end
    local brain = engineer:GetAIBrain()
    for _, resource in ipairs({'MASS', 'ENERGY'}) do
        brain:GiveStorage(resource, 1000000)
        brain:GiveResource(resource, 1000000)
    end
    IssueBuildMobile({engineer}, {x, 0, z}, blueprint, {})
    return 'ok'
end
