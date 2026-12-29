-- A beam comes out of the barrel, wherever that points, and not out of where it was before the
-- turret turned.
gate.want = 7
gate.ticks = 3000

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
    local x, z = site(70)
    for _, thing in GetReclaimablesInRect(Rect(x - 10, z - 10, x + 80, z + 80)) or {} do
        if thing.Destroy then thing:Destroy() end
    end
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    -- The unit looks along +z and the target stands beside it, so the turret
    -- has a quarter turn to make.
    local spider = place('url0402', 'ARMY_1', 20, 35)
    spider:SetImmobile(true)
    local target = place('ueb1101', 'ARMY_2', 38, 41)
    target:SetMaxHealth(1000000)
    target:SetHealth(target, 1000000)
    local weapon
    for i = 1, spider:GetWeaponCount() do
        if spider:GetWeapon(i).Label == 'MainGun' then weapon = spider:GetWeapon(i) end
    end
    local beam, muzzle = weapon.Beams[1].Beam, weapon.Beams[1].Muzzle
    local kinds, casts, off, bend, last = {}, 0, 0, 0, nil
    local shipped = beam.OnImpact
    beam.OnImpact = function(self, kind, what)
        casts = casts + 1
        last = kind
        kinds[kind] = (kinds[kind] or 0) + 1
        local from, to = self:GetPosition(0), self:GetPosition(1)
        off = math.max(off, VDist3(from, spider:GetPosition(muzzle)))
        local wx, wy, wz = spider:GetBoneDirection(muzzle)
        local length = VDist3(from, to)
        bend = math.max(bend, VDist3(to, { from[1] + wx * length, from[2] + wy * length, from[3] + wz * length }) / length)
        return shipped(self, kind, what)
    end
    local function text()
        local out = ''
        for kind, n in kinds do out = out .. ' ' .. kind .. ' (' .. n .. ')' end
        return out
    end
    WaitTicks(150)
    local p, m = spider:GetPosition(), spider:GetPosition(muzzle)
    gate.row(casts > 10 and off < 0.01, casts .. ' casts, the farthest begins ' .. off .. ' from the muzzle')
    gate.row(bend < 0.01, 'and none leaves the line of the barrel by more than ' .. bend .. ' of its length')
    gate.row(m[1] - p[1] > 0.5, 'the muzzle has swung round to the target: ' .. m[1] - p[1] .. ' to its side of the hull')
    gate.row((kinds.Unit or 0) > 10, 'struck:' .. text())

    -- The target is suddenly behind it. The beam does not follow until the
    -- turret has turned.
    kinds, casts = {}, 0
    Warp(target, { x + 2, GetSurfaceHeight(x + 2, z + 29), z + 29 })
    local missed, waited = 0, 0
    while not kinds.Unit and waited < 200 do
        WaitTicks(2)
        waited = waited + 1
        missed = casts - (kinds.Unit or 0)
    end
    gate.row(kinds.Unit and missed > 3, 'with the target moved behind it, it missed ' .. missed .. ' times before it struck again')
    gate.row(off < 0.01 and bend < 0.01, 'and still came out of the barrel')
    gate.row(not kinds.None and (kinds.Air or kinds.Terrain), 'missing is' .. text())
    gate.done()
end)
