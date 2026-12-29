-- A url0103, and within its range an enemy building with much health that holds its fire. True if both are
-- there.
return function(x, z)
    __osc_emp = CreateUnit('url0103', 1, x, GetSurfaceHeight(x, z), z, 0, 0, 0, 1)
    __osc_svic = CreateUnit('ueb2101', 2, x + 12, GetSurfaceHeight(x + 12, z), z, 0, 0, 0, 1)
    if not __osc_emp or not __osc_svic then return false end
    __osc_svic:SetCanTakeDamage(true)
    __osc_svic:SetFireState(1)
    __osc_shp0 = __osc_svic:GetHealth()
    return true
end
