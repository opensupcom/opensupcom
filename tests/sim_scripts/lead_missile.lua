-- Missile defence leads the missile. A gun's lead takes the velocity of its target whatever
-- that is.
gate.want = 3
gate.ticks = 4000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5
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
    local x, z = site(60)
    for _, thing in GetReclaimablesInRect(Rect(x - 10, z - 10, x + 70, z + 70)) or {} do
        if thing.Destroy then thing:Destroy() end
    end
    local gun = CreateUnitHPR('ueb4201', 'ARMY_1', x + 30, GetSurfaceHeight(x + 30, z + 20), z + 20, 0, 0, 0)
    local launcher = CreateUnitHPR('uel0111', 'ARMY_2', x + 2, GetSurfaceHeight(x + 2, z + 40), z + 40, 0, 0, 0)
    launcher:SetFireState(1)
    WaitTicks(30)
    local weapon = gun:GetWeapon(1)
    local bp = weapon:GetBlueprint()
    local muzzle = bp.RackBones[1].MuzzleBones[1]

    -- A missile that crosses in front of the gun, level and at a steady speed.
    local led, unled, n, speed = 0, 0, 0, 0
    for _ = 1, 6 do
        launcher:GetWeapon(1):SetTargetGround(gun:GetPosition())
        local missile = launcher:GetWeapon(1):CreateProjectile(launcher:GetWeapon(1):GetBlueprint().RackBones[1].MuzzleBones[1])
        missile:TrackTarget(false)
        -- It is there to be aimed at, not to be shot down.
        missile:SetCollision(false)
        missile.OnCollisionCheck = function() return false end
        missile.OnDamage = function() end
        missile:SetLifetime(30)
        missile:SetAcceleration(0)
        missile:SetMaxSpeed(12)
        missile:SetBallisticAcceleration(0)
        Warp(missile, Vector(x + 2, GetSurfaceHeight(x + 2, z + 34) + 8, z + 34))
        missile:SetVelocity(1, 0, 0)
        missile:SetVelocity(12)
        local last
        for _ = 1, 45 do
            WaitTicks(1)
            if missile:BeenDestroyed() then break end
            local at = missile:GetPosition()
            local vx, vz = 0, 0
            if last then vx, vz = at[1] - last[1], at[3] - last[2] end
            last = { at[1], at[3] }
            if weapon:GetCurrentTarget() == missile and gun:GetWeapon(1).AimControl:OnTarget() and at[1] > x + 12 then
                local from = gun:GetPosition(muzzle)
                local ax, _, az = gun:GetBoneDirection(muzzle)
                local dx, dz = at[1] - from[1], at[3] - from[3]
                local flight = math.sqrt(dx * dx + dz * dz) / bp.MuzzleVelocity * 10
                -- Degrees the barrel is off a point, seen from above.
                local function off(px, pz)
                    local turn = math.atan2(ax, az) - math.atan2(px, pz)
                    return math.abs(turn) * 180 / math.pi
                end
                unled = unled + off(dx, dz)
                led = led + off(dx + vx * flight, dz + vz * flight)
                speed = speed + math.sqrt(vx * vx + vz * vz) * 10
                n = n + 1
            end
        end
        if not missile:BeenDestroyed() then missile:Destroy() end
        WaitTicks(20)
    end
    gate.row(n > 10, 'the gun was on a missile for ' .. n .. ' ticks')
    gate.row(speed / math.max(n, 1) > 5, 'which flew at ' .. speed / math.max(n, 1))
    gate.row(led < unled / 2, 'its barrel was ' .. led / math.max(n, 1) .. ' degrees off where the missile would be, '
        .. unled / math.max(n, 1) .. ' off where it was')
    gate.done()
end)
