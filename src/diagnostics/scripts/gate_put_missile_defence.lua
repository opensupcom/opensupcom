-- Puts a missile defence and a missile that flies at it from 40 ogrids away. The enemy only has to be there,
-- since the missile is made directly. Returns the id of the defence, or what is missing.
return function(defence, missile, x, z, ammo)
    __osc_d = CreateUnit(defence, 1, x, GetSurfaceHeight(x, z), z)
    if not __osc_d then return 'no unit' end
    __osc_d:SetMaxHealth(4000000)
    __osc_d:SetHealth(__osc_d, 4000000)
    local brain = __osc_d:GetAIBrain()
    brain:GiveStorage('ENERGY', 1000000)
    brain:GiveResource('ENERGY', 1000000)
    if ammo > 0 then __osc_d:GiveTacticalSiloAmmo(ammo) end
    __osc_s = CreateUnit(defence, 2, x - 40, GetSurfaceHeight(x - 40, z) + 4, z)
    if not __osc_s then return 'no shooter' end
    __osc_w = __osc_send_missile(__osc_s, missile, __osc_d, 2, 0, 0)
    if not __osc_w then return 'no missile' end
    __osc_w:SetLifetime(60)
    return __osc_d:GetEntityId()
end
