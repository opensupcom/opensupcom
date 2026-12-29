-- An order to build as the scripts give it.
return function(id, blueprint, x, y, z)
    IssueBuildMobile({GetEntityById(id)}, {x, y, z}, blueprint, {})
end
