-- The class of a collision beam hears Enable and Disable, by which its script makes the muzzle
-- flash, the beam and its end.
gate.want = 4
gate.ticks = 2000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(50)
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local spider = place('url0402', 'ARMY_1', 20, 20)
    local weapon
    for i = 1, spider:GetWeaponCount() do
        if spider:GetWeapon(i).Label == 'MainGun' then weapon = spider:GetWeapon(i) end
    end
    local beam = weapon.Beams[1].Beam
    WaitTicks(20)
    gate.row(not beam:IsEnabled() and table.getn(beam.BeamEffectsBag) == 0,
        'a Monkeylord with nothing to shoot at has ' .. table.getn(beam.BeamEffectsBag) .. ' beam effects')
    local target = place('ueb1101', 'ARMY_2', 35, 20)
    target:SetCanTakeDamage(false)
    local on, most, bare = 0, 0, 0
    for _ = 1, 100 do
        WaitTicks(2)
        if beam:IsEnabled() then
            on = on + 1
            local n = table.getn(beam.BeamEffectsBag)
            most = math.max(most, n)
            if n == 0 then bare = bare + 1 end
        end
    end
    local want = table.getn(beam.FxBeamStartPoint) + table.getn(beam.FxBeamEndPoint) + 1
    gate.row(on > 0 and bare == 0, 'its beam was on ' .. on .. ' of 100 times, without effects ' .. bare .. ' of those')
    gate.row(most == want, 'with ' .. most .. ' effects, its class names ' .. want)
    target:Destroy()
    for _ = 1, 200 do
        if not beam:IsEnabled() then break end
        WaitTicks(2)
    end
    gate.row(not beam:IsEnabled() and table.getn(beam.BeamEffectsBag) == 0,
        'the target gone, the beam is ' .. (beam:IsEnabled() and 'on' or 'off') .. ' with '
        .. table.getn(beam.BeamEffectsBag) .. ' effects')
    gate.done()
end)
