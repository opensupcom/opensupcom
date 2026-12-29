-- Two tanks that are enemies. Returns the health of both, and their ids.
return function(ax, az, bx, bz)
    local a = CreateUnit('uel0201', 1, ax, GetSurfaceHeight(ax, az), az, 0, 0, 0)
    local b = CreateUnit('url0107', 2, bx, GetSurfaceHeight(bx, bz), bz, 0, 0, 0)
    if not a or not b then return end
    __b13_a, __b13_b = a, b
    return a:GetMaxHealth(), b:GetMaxHealth(), a:GetEntityId(), b:GetEntityId()
end
