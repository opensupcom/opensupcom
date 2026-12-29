-- One unit from a factory.
return function(id, blueprint)
    IssueBuildFactory({GetEntityById(id)}, blueprint, 1)
end
