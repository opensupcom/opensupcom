-- Has the computer's brain order a building from an engineer. Returns whether it may stand at that place.
return function(engineer, blueprint, x, z)
    local builder = GetEntityById(engineer)
    local brain = builder:GetAIBrain()
    local may = brain:CanBuildStructureAt(blueprint, {x, 0, z})
    brain:BuildStructure(builder, blueprint, {x, z, 0}, false)
    return may
end
