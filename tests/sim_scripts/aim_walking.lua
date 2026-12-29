-- A walker keeps its turret on the target. Manipulators run by their precedence: first the walk
-- (0), then the turret (10) on top of it.
gate.want = 6
gate.ticks = 3000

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
    local x, z = site(64)
    for _, thing in GetReclaimablesInRect(Rect(x - 10, z - 10, x + 74, z + 74)) or {} do
        if thing.Destroy then thing:Destroy() end
    end
    -- A gun fires at what its army knows of, and this may be beyond its sight.
    CreateUnitHPR('ueb3101', 'ARMY_1', x + 4, GetSurfaceHeight(x + 4, z + 4), z + 4, 0, 0, 0)
    for _, case in { { 'Monkeylord', 'url0402', 'MainGun' }, { 'Colossus', 'ual0401', 'EyeWeapon' },
        { 'Harbinger', 'ual0303', 'FrontTurret01' } } do
        local walker = CreateUnitHPR(case[2], 'ARMY_1', x + 32, GetSurfaceHeight(x + 32, z + 8), z + 8, 0, 0, 0)
        local target = CreateUnitHPR('ueb1101', 'ARMY_2', x + 42, GetSurfaceHeight(x + 42, z + 30), z + 30, 0, 0, 0)
        target:SetMaxHealth(1000000)
        target:SetHealth(target, 1000000)
        local weapon
        for i = 1, walker:GetWeaponCount() do
            local w = walker:GetWeapon(i)
            if w.Label == case[3] then weapon = w else w:SetEnabled(false) end
        end
        local muzzle = weapon:GetBlueprint().RackBones[1].MuzzleBones[1]
        WaitTicks(table.getn(ListArmies())) -- each tick one army looks around
        IssueMove({ walker }, { x + 32, GetSurfaceHeight(x + 32, z + 40), z + 40 })
        local sum, n = 0, 0
        for tick = 1, 60 do
            WaitTicks(1)
            -- The first ticks are the turret's to turn in.
            if tick > 25 and walker:IsMoving() then
                local from, box = walker:GetPosition(muzzle), target:GetCollisionExtents()
                local dx, dy, dz = (box.Min[1] + box.Max[1]) / 2 - from[1], (box.Min[2] + box.Max[2]) / 2 - from[2],
                    (box.Min[3] + box.Max[3]) / 2 - from[3]
                local ax, ay, az = walker:GetBoneDirection(muzzle)
                local cos = (ax * dx + ay * dy + az * dz) / math.sqrt(dx * dx + dy * dy + dz * dz)
                sum = sum + math.acos(math.min(1, math.max(-1, cos))) * 180 / math.pi
                n = n + 1
            end
        end
        local lost = 1000000 - target:GetHealth()
        gate.row(n > 20 and sum / n < 5,
            case[1] .. ': walking for ' .. n .. ' ticks, its muzzle was ' .. (n > 0 and sum / n or -1) .. ' degrees off the target on average')
        gate.row(lost > weapon:GetBlueprint().Damage, case[1] .. ': the target lost ' .. lost)
        walker:Destroy()
        target:Destroy()
        WaitTicks(5)
    end
    gate.done()
end)
