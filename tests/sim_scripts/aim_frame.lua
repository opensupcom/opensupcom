-- A turret aims in the frame of its own bones: whichever way the unit was made to face, however
-- its building leans, and whatever body carries the turret. A beam leaves along the barrel, so
-- it shows where that points.
gate.want = 22
gate.ticks = 6000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 0.5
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
    local size = 64
    local x, z = site(size)
    for _, thing in GetReclaimablesInRect(Rect(x - 10, z - 10, x + size + 10, z + size + 10)) or {} do
        if thing.Destroy then thing:Destroy() end
    end
    local mx, mz = x + size / 2, z + size / 2

    -- One shooter in the middle, created facing `heading` degrees and leaning
    -- `lean` degrees about its own side axis. The target stands `bearing`
    -- degrees to the side of where it faces.
    local function duel(name, bp, label, victim, dist, heading, lean, bearing)
        local h = heading * math.pi / 180
        local shooter = CreateUnitHPR(bp, 'ARMY_1', mx, GetSurfaceHeight(mx, mz), mz, 0, h, 0)
        if lean ~= 0 then
            local a = lean * math.pi / 360
            local sh, ch = math.sin(h / 2), math.cos(h / 2)
            shooter:SetOrientation({ ch * math.sin(a), sh * math.cos(a), -sh * math.sin(a), ch * math.cos(a) }, true)
        end
        if not EntityCategoryContains(categories.STRUCTURE, shooter) then shooter:SetImmobile(true) end
        local to = h + bearing * math.pi / 180
        local tx, tz = mx + math.sin(to) * dist, mz + math.cos(to) * dist
        local target = CreateUnitHPR(victim, 'ARMY_2', tx, GetSurfaceHeight(tx, tz), tz, 0, 0, 0)
        target:SetFireState(1)
        target:SetMaxHealth(1000000)
        target:SetHealth(target, 1000000)
        local weapon
        for i = 1, shooter:GetWeaponCount() do
            local w = shooter:GetWeapon(i)
            if w.Label == label then weapon = w else w:SetEnabled(false) end
        end
        WaitTicks(120)
        -- The bone the shot leaves from. The Colossus names another one as its
        -- TurretBoneMuzzle, which its model tilts five degrees off this.
        local muzzle = weapon:GetBlueprint().RackBones[1].MuzzleBones[1]
        local from, box = shooter:GetPosition(muzzle), target:GetCollisionExtents()
        local dx, dy, dz = (box.Min[1] + box.Max[1]) / 2 - from[1], (box.Min[2] + box.Max[2]) / 2 - from[2],
            (box.Min[3] + box.Max[3]) / 2 - from[3]
        local ax, ay, az = shooter:GetBoneDirection(muzzle)
        local cos = (ax * dx + ay * dy + az * dz) / math.sqrt(dx * dx + dy * dy + dz * dz)
        local off = math.acos(math.min(1, math.max(-1, cos))) * 180 / math.pi
        local lost = 1000000 - target:GetHealth()
        -- Room for the drop a shell is aimed over and for aiming at a bone.
        gate.row(off < 5, name .. ': the muzzle points ' .. off .. ' degrees off the target')
        gate.row(lost > weapon:GetBlueprint().Damage, name .. ': the target lost ' .. lost)
        shooter:Destroy()
        target:Destroy()
        WaitTicks(5)
    end

    duel('Colossus, T1 tank', 'ual0401', 'EyeWeapon', 'uel0201', 24, 0, 0, 0)
    duel('Colossus, T1 generator', 'ual0401', 'EyeWeapon', 'ueb1101', 24, 0, 0, 20)
    duel('Monkeylord created facing 45', 'url0402', 'MainGun', 'ueb1101', 20, 45, 0, 30)
    duel('Monkeylord created facing 90', 'url0402', 'MainGun', 'ueb1101', 20, 90, 0, -30)
    duel('Monkeylord created facing -90', 'url0402', 'MainGun', 'ueb1101', 20, -90, 0, 0)
    duel('point defence leaning 15 forward', 'ueb2101', 'MainGun', 'ueb1101', 18, 0, 15, 0)
    duel('point defence leaning 15 sideways', 'ueb2101', 'MainGun', 'ueb1101', 18, 0, 15, 90)
    duel('point defence facing 120, leaning 15', 'ueb2101', 'MainGun', 'ueb1101', 18, 120, 15, 40)
    duel('tank created facing 90', 'uel0201', 'MainGun', 'ueb1101', 14, 90, 0, 40)
    duel('two-armed bot created facing 135', 'uel0303', 'HeavyPlasma01', 'ueb1101', 18, 135, 0, 60)
    duel('two-armed bot created facing 180', 'uel0303', 'HeavyPlasma01', 'ueb1101', 18, 180, 0, -20)
    gate.done()
end)
