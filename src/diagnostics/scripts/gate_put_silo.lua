-- Makes a launcher with three missiles, of which only the weapon with that label is on, and a tank `reach`
-- away. Both have so much health that the damage can be read as a number, and no tree is in the way.
return function(blueprint, nuke, label, x, z, reach)
    __osc_u = CreateUnit(blueprint, 1, x, GetSurfaceHeight(x, z), z)
    if not __osc_u then return 'no unit' end
    __osc_u:SetMaxHealth(400000)
    __osc_u:SetHealth(__osc_u, __osc_u:GetMaxHealth())
    local at, room = __osc_u:GetPosition(), 12
    local near = GetReclaimablesInRect(Rect(at[1] - room, at[3] - room, at[1] + room, at[3] + room))
    if near then
        for _, prop in near do
            if prop.IsProp then prop:Destroy() end
        end
    end
    -- Some of the weapons need energy.
    local brain = __osc_u:GetAIBrain()
    for _, resource in {'ENERGY', 'MASS'} do
        brain:GiveStorage(resource, 1000000)
        brain:GiveResource(resource, 1000000)
    end
    if nuke then
        __osc_u:GiveNukeSiloAmmo(3)
    else
        __osc_u:GiveTacticalSiloAmmo(3)
    end
    for _, w in __osc_u:GetBlueprint().Weapon do
        if w.Label and w.Label ~= label then __osc_u:SetWeaponEnabledByLabel(w.Label, false) end
    end
    __osc_tx, __osc_tz = x + reach, z
    __osc_t = CreateUnit('uel0201', 2, __osc_tx, GetSurfaceHeight(__osc_tx, z), z)
    if not __osc_t then return 'no target' end
    __osc_t:SetMaxHealth(400000)
    __osc_t:SetHealth(__osc_t, 400000)
    return __osc_u:GetEntityId()
end
