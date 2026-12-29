-- Orders one aircraft from the factory of the test, with a rally point, so that it has somewhere to fly.
return function(blueprint, x, z)
    IssueClearFactoryCommands({__osc_ab})
    IssueFactoryRallyPoint({__osc_ab}, {x, GetSurfaceHeight(x, z), z})
    IssueBuildFactory({__osc_ab}, blueprint, 1)
end
