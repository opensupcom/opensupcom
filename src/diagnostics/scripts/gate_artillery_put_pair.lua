-- Puts a gun, and a building for it to shoot at. One that moves gets level ground, as one that is built has.
return function(gun, target, x, z, target_x, room)
    if (__blueprints[gun].Physics.MotionType or 'RULEUMT_None') ~= 'RULEUMT_None' then
        FlattenMapRect(x - room, z - room, 2 * room, 2 * room, GetTerrainHeight(x, z))
    end
    __osc_a = CreateUnit(gun, 1, x, GetSurfaceHeight(x, z), z)
    __osc_t = CreateUnit(target, 2, target_x, GetSurfaceHeight(target_x, z), z)
    __osc_a:SetHealth(__osc_a, __osc_a:GetMaxHealth())
    -- The big guns need energy before they fire, and nothing else here makes any.
    __osc_a:SetProductionPerSecondEnergy(100000)
    __osc_a:SetProductionActive(true)
    __osc_t:SetHealth(__osc_t, __osc_t:GetMaxHealth())
    __osc_hp0 = __osc_t:GetHealth()
end
