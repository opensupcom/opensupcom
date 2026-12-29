-- Makes a unit of the first army and another one beside it, and keeps both in globals of these names. True
-- if both are there.
return function(first, first_blueprint, second, second_blueprint, second_army, x, z, distance)
    rawset(_G, first, CreateUnit(first_blueprint, 1, x, GetSurfaceHeight(x, z), z))
    x = x + distance
    rawset(_G, second, CreateUnit(second_blueprint, second_army, x, GetSurfaceHeight(x, z), z))
    return rawget(_G, first) and rawget(_G, second) and true or false
end
