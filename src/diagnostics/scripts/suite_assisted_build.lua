-- An engineer begins a building and another one helps, by guarding the first one, or with
-- `guard_building` the building once it is there. Returns the numbers of both.
return function(blueprint, structure, x, z, guard_building)
    local builder = CreateUnit(blueprint, 1, x, GetSurfaceHeight(x, z), z)
    local helper = CreateUnit(blueprint, 1, x + 2, GetSurfaceHeight(x + 2, z), z)
    builder:SetHealth(builder, builder:GetMaxHealth())
    helper:SetHealth(helper, helper:GetMaxHealth())
    local brain = builder:GetAIBrain()
    brain:GiveStorage('MASS', 1000000)
    brain:GiveResource('MASS', 1000000)
    brain:GiveStorage('ENERGY', 1000000)
    brain:GiveResource('ENERGY', 1000000)

    if guard_building then
        ForkThread(function()
            while not builder.UnitBeingBuilt do WaitTicks(1) end
            IssueGuard({helper}, builder.UnitBeingBuilt)
        end)
    else
        IssueGuard({helper}, builder)
    end
    IssueBuildMobile({builder}, {x + 6, GetSurfaceHeight(x + 6, z), z}, structure, {})
    return builder:GetEntityId(), helper:GetEntityId()
end
