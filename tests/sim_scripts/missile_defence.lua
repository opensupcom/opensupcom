-- A missile takes no more shooters than its blueprint's DesiredShooterCap (3 where it says
-- nothing), and the next defence looks for another one (exe 0x005ded23). And a homing shot
-- flies at the point its weapon aims at, not at the target's feet (0x006a339a).
gate.want = 6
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
    local x, z = site(64)
    local ground = GetSurfaceHeight(x, z)
    -- The game's own tactical missile, as the game writes its cap.
    local id = '/projectiles/tifmissilecruise01/tifmissilecruise01_proj.bp'
    local bp = __blueprints[id]
    local shipped = bp.DesiredShooterCap
    local enemy = CreateUnitHPR('ueb1101', 'ARMY_2', x + 60, ground, z + 60, 0, 0, 0)
    enemy:SetCanTakeDamage(false)

    -- The tallest building whose blueprint names no aim points: its point is half its SizeY up.
    local function hang(dx, dz, other)
        local missile = gate.send(enemy, other or id, Vector(x + 32, ground, z + 200), 0, 20, 0, 0, 1, 0)
        missile.Trash:Destroy() -- FAF's script has no plan for one that hangs still
        missile:SetCollision(false)
        missile:TrackTarget(false)
        missile:SetLifetime(1000)
        missile:SetBallisticAcceleration(0)
        missile:SetAcceleration(0)
        missile:SetVelocity(0)
        missile:SetPosition(Vector(x + dx, ground + 12, z + dz), true)
        return missile
    end
    local function share(count, cap)
        bp.DesiredShooterCap = cap
        local near, far = hang(20, 26), hang(20, 34)
        bp.DesiredShooterCap = shipped
        local towers = {}
        for i = 1, count do
            local tx = x + 8 + 3 * i
            local tower = CreateUnitHPR('ueb4201', 'ARMY_1', tx, GetSurfaceHeight(tx, z + 20), z + 20, 0, 0, 0)
            tower:GetWeapon(1).OnFire = function() end
            table.insert(towers, tower)
        end
        local n, f = 0, 0
        for _ = 1, 25 do
            WaitTicks(1)
            local a, b = 0, 0
            for _, tower in towers do
                local target = tower:GetWeapon(1):GetCurrentTarget()
                if target == near then a = a + 1 elseif target == far then b = b + 1 end
            end
            n, f = math.max(n, a), math.max(f, b)
        end
        for _, tower in towers do tower:Destroy() end
        near:Destroy()
        far:Destroy()
        WaitTicks(2)
        return n, f
    end
    local n, f = share(3, 1)
    gate.row(n == 1 and f == 1, 'cap 1, three defences: ' .. n .. ' on the near missile, ' .. f .. ' on the far one')
    n, f = share(3, 2)
    gate.row(n == 2 and f > 0 and f <= 2, 'cap 2: ' .. n .. ' and ' .. f)
    n, f = share(5, shipped)
    local cap = shipped or 3
    gate.row(n == math.min(5, cap) and f > 0 and f <= cap, 'as shipped, cap ' .. (shipped or 'none') .. ', five defences: ' .. n .. ' and ' .. f)

    -- The tallest building whose blueprint names no aim points: its point is half its SizeY up.
    local tall, height
    for id, b in __blueprints do
        if string.len(id) == 7 and b.Physics and b.Physics.MotionType == 'RULEUMT_None' and b.Categories and b.Weapon == nil
            and not (b.AI and b.AI.TargetBones) and (b.CollisionOffsetY or 0) == 0 and (b.SizeY or 0) < 8 and (b.SizeX or 0) < 8
            and (not height or b.SizeY > height or (b.SizeY == height and id < tall)) then
            tall, height = id, b.SizeY
        end
    end
    local target = CreateUnitHPR(tall, 'ARMY_1', x + 32, GetSurfaceHeight(x + 32, z + 10), z + 10, 0, 0, 0)
    target:SetCanTakeDamage(false)
    WaitTicks(2)
    local feet = target:GetPosition()
    local middle = feet[2] + height / 2
    -- (FAF's tactical missiles choose a place on the ground of their own.)
    local missile = hang(32, 40, '/projectiles/taamissileflayer01/taamissileflayer01_proj.bp')
    missile:SetPosition(Vector(x + 32, feet[2] + 2, z + 40), true)
    missile:SetMaxSpeed(5)
    missile:SetVelocity(0, 0, -5)
    missile:SetNewTarget(target)
    missile:SetTurnRate(360)
    missile:TrackTarget(true)
    local at
    for _ = 1, 40 do
        WaitTicks(1)
        local p = missile:GetPosition()
        local vx, vy, vz = missile:GetVelocity()
        -- Where it comes to on the way it now flies.
        if vz < 0 then at = p[2] + vy * (feet[3] - p[3]) / vz end
    end
    gate.row(height > 1, tall .. ' is ' .. height .. ' tall')
    gate.row(at and math.abs(at - middle) < 0.2, 'a homing missile makes for ' .. (at or 0) - feet[2] .. ' above them')
    local aim = missile:GetCurrentTargetPosition()
    gate.row(math.abs(aim[2] - middle) < 0.2, 'and says so: ' .. aim[2] - feet[2])
    missile:Destroy()
    target:Destroy()
    gate.done()
end)
