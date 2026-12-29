-- A unit of the first army, on the ground or the water there. Returns its number, or 0.
return function(blueprint, x, z)
    local unit = CreateUnit(blueprint, 1, x, GetSurfaceHeight(x, z), z)
    return unit and tonumber(unit:GetEntityId()) or 0
end
