-- ProjectileLifetimeUsesMultiplier gives a shot that many times the flight to the end of its
-- weapon's range.
gate.want = 4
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
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    -- Every shot of a gun, followed until it is gone. Its target flies high and
    -- is taken away as soon as the shot has left, so the shot hits nothing.
    local flyer
    local function follow(bp)
        local gun = place(bp, 'ARMY_1', 20, 30)
        local weapon = gun:GetWeapon(1)
        local w = weapon:GetBlueprint()
        local longest, farthest, count = 0, 0, 0
        local shipped = weapon.CreateProjectile
        weapon.CreateProjectile = function(self, bone)
            local shot = shipped(self, bone)
            local p = shot:GetPosition()
            local from = { p[1], p[2], p[3] }
            ForkThread(function()
                local ticks = 0
                while not shot:BeenDestroyed() and ticks < 400 do
                    farthest = math.max(farthest, VDist3(shot:GetPosition(), from))
                    WaitTicks(2)
                    ticks = ticks + 1
                end
                count = count + 1
                longest = math.max(longest, ticks)
            end)
            return shot
        end
        flyer = place('uea0107', 'ARMY_2', 20 + w.MaxRadius * 0.6, 30)
        flyer:SetCanTakeDamage(false)
        flyer:SetCanBeKilled(false)
        flyer:SetCollisionShape('None')
        flyer:SetFireState(1)
        local keep = { x + 20 + w.MaxRadius * 0.6, GetSurfaceHeight(x + 20, z + 30), z + 30 }
        ForkThread(function()
            local it = flyer
            while not it:BeenDestroyed() do
                IssueClearCommands({ it })
                IssueMove({ it }, keep)
                WaitTicks(10)
            end
        end)
        WaitTicks(100)
        flyer:Destroy()
        WaitTicks(200)
        gun:Destroy()
        return w, count, longest, farthest
    end

    -- A gun fires at what its army knows of, and this is beyond its sight.
    place('ueb3101', 'ARMY_1', 20, 50)
    for _, bp in { 'ueb2104', 'uab2104' } do
        local w, count, longest, farthest = follow(bp)
        local flights = w.ProjectileLifetimeUsesMultiplier
        local ticks = flights and flights * w.MaxRadius / w.MuzzleVelocity * 10
        -- Its lifetime begins behind the tick it is made in, and the script hears of its end a
        -- tick after it: it is seen in two ticks more than its lifetime has.
        gate.row(flights and count > 0 and math.abs(longest - 2 - ticks) <= 0.501,
            bp .. ': ' .. count .. ' shots that hit nothing, the longest was there for ' .. longest .. ' ticks, '
            .. tostring(flights) .. ' flights to the end of its range are ' .. tostring(ticks))
        -- It moves in every tick of its lifetime and in the one it is made in, no more.
        gate.row(farthest >= w.MaxRadius and farthest <= w.MaxRadius * (flights or 0) + w.MuzzleVelocity * 0.15,
            bp .. ': the farthest went ' .. farthest .. ', its range is ' .. w.MaxRadius)
    end
    gate.done()
end)
