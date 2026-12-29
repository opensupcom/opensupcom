-- Where a factory sends what it builds.
return function(id)
    local at = GetEntityById(id):GetRallyPoint()
    return at[1], at[3]
end
