-- Puts a unit on the ground at another place.
return function(id, x, z)
    Warp(GetEntityById(id), Vector(x, GetTerrainHeight(x, z), z))
end
