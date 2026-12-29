-- An order to build as the AI gives it. The place is { x, z, 0 }.
return function(id, blueprint, x, z)
    local builder = GetEntityById(id)
    builder:GetAIBrain():BuildStructure(builder, blueprint, {x, z, 0}, false)
end
