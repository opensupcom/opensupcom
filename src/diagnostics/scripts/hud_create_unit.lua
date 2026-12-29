-- A unit on the ground at a point; returns its id, or 0 if it was refused.
return function(blueprint, army, x, z)
    local unit = CreateUnit(blueprint, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    return unit and unit:GetEntityId() or 0
end
