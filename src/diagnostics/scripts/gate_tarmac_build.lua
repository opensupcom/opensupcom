-- Makes a builder and has it put up something; the global has what it is building.
return function(builder, x, z, blueprint, site_x, site_z)
    __osc_tm_b = CreateUnit(builder, 1, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    if not __osc_tm_b then return 'nobuilder' end
    local brain = __osc_tm_b:GetAIBrain()
    for _, resource in {'MASS', 'ENERGY'} do
        brain:GiveStorage(resource, 1000000)
        brain:GiveResource(resource, 1000000)
    end
    __osc_tm_sub = nil
    local shipped = __osc_tm_b.OnStartBuild
    __osc_tm_b.OnStartBuild = function(self, building, order)
        if shipped then shipped(self, building, order) end
        __osc_tm_sub = building
    end
    IssueBuildMobile({__osc_tm_b}, {site_x, 0, site_z}, blueprint, {})
    return 'ok'
end
