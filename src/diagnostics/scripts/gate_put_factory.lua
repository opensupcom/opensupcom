-- Makes a factory with a rally point and orders two units from it. Returns its id.
return function(factory, product, x, z, rally_x, rally_z)
    local unit = CreateUnit(factory, 1, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    unit:SetHealth(unit, unit:GetMaxHealth())
    local brain = unit:GetAIBrain()
    for _, resource in {'MASS', 'ENERGY'} do
        brain:GiveStorage(resource, 1000000)
        brain:GiveResource(resource, 1000000)
    end
    IssueClearFactoryCommands({unit})
    IssueFactoryRallyPoint({unit}, {rally_x, GetSurfaceHeight(rally_x, rally_z), rally_z})
    IssueBuildFactory({unit}, product, 2)
    return unit:GetEntityId()
end
