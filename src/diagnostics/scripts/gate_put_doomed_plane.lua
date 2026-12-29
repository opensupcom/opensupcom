-- An interceptor in the air, and an enemy tank right below it. True if both are there.
return function(x, z)
    __osc_plane = CreateUnit('uea0102', 1, x, 40, z, 0, 0, 0, 1)
    __osc_vic = CreateUnit('uel0201', 2, x, 0, z, 0, 0, 0, 1)
    if not __osc_plane or not __osc_vic then return false end
    -- So that it falls and is not blown up in the air by chance, and is still there when it has landed.
    __osc_plane.DestroyNoFallRandomChance = 0
    __osc_plane.DeathThreadDestructionWaitTime = 30
    __osc_vic:SetCanTakeDamage(true)
    return true
end
