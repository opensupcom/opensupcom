-- An attack order is led by the first weapon, in the blueprint's order, that can hit the
-- target. The unit closes in until that one reaches it, not the one with the longest range.
gate.want = 7
gate.ticks = 4000

local function site(w, d, water)
    for z = 40, 984 - d, 8 do
        for x = 40, 984 - w, 8 do
            local good = true
            for dz = 0, d, 4 do
                for dx = 0, w, 4 do
                    local ground, surface = GetTerrainHeight(x + dx, z + dz), GetSurfaceHeight(x + dx, z + dz)
                    if water then good = surface - ground >= 5
                    else good = surface == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5 end
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end
local function place(bp, army, x, z)
    return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end
local function apart(a, q)
    local p = a:GetPosition()
    return VDist2(p[1], p[3], q[1], q[3])
end
-- Counts the shots of a unit's weapons that may hit surface targets, or aircraft.
local function count_shots(unit)
    local shots = { n = 0 }
    for i = 1, unit:GetWeaponCount() do
        local weapon = unit:GetWeapon(i)
        local shipped = weapon.OnWeaponFired
        weapon.OnWeaponFired = function(self) shots.n = shots.n + 1 return shipped(self) end
    end
    return shots
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(40, 100, true)
    local frigate = place('ues0103', 'ARMY_1', x + 20, z + 10)
    local main, far = frigate:GetWeapon(1):GetBlueprint().MaxRadius, 0
    for i = 1, frigate:GetWeaponCount() do far = math.max(far, frigate:GetWeapon(i):GetBlueprint().MaxRadius or 0) end
    local target = place('ueb3102', 'ARMY_2', x + 20, z + 10 + far + 15)
    local shots, full = count_shots(frigate), target:GetHealth()
    IssueAttack({ frigate }, target)
    WaitTicks(400)
    local left = target:BeenDestroyed() and 0 or target:GetHealth()
    local distance = apart(frigate, { x + 20, 0, z + 10 + far + 15 })
    gate.row(main < far and distance <= main,
        'a frigate whose cannon reaches ' .. main .. ' and whose longest gun ' .. far .. ' closes to ' .. distance)
    gate.row(shots.n > 0 and left < full, 'it fires ' .. shots.n .. ' times and the target has ' .. left .. ' of ' .. full)
    if not target:BeenDestroyed() then target:Destroy() end
    frigate:Destroy()

    x, z = site(80, 40, false)
    local flyer = place('uea0107', 'ARMY_2', x + 60, z + 20)
    flyer:SetCanTakeDamage(false)
    flyer:SetFireState(1)
    local stay = { x + 60, GetSurfaceHeight(x + 60, z + 20), z + 20 }
    ForkThread(function()
        while not flyer:BeenDestroyed() do
            IssueClearCommands({ flyer })
            IssueMove({ flyer }, stay)
            WaitTicks(10)
        end
    end)
    WaitTicks(5)
    local car = place('uel0104', 'ARMY_1', x + 10, z + 20)
    shots = count_shots(car)
    IssueAttack({ car }, flyer)
    WaitTicks(250)
    distance = apart(car, flyer:GetPosition())
    local reach
    for i = 1, car:GetWeaponCount() do
        local bp = car:GetWeapon(i):GetBlueprint()
        if not reach and bp.RangeCategory == 'UWRC_AntiAir' then reach = bp.MaxRadius end
    end
    gate.row(distance <= reach + 2, 'a flak car whose first gun reaches ' .. reach .. ' closes to ' .. distance .. ' of an aircraft')
    gate.row(shots.n > 0, 'and fires ' .. shots.n .. ' times')
    car:Destroy()

    local tank = place('uel0201', 'ARMY_1', x + 10, z + 20)
    WaitTicks(5)
    IssueAttack({ tank }, flyer)
    WaitTicks(50)
    gate.row(table.getn(tank:GetCommandQueue()) == 0 and apart(tank, { x + 10, 0, z + 20 }) < 3,
        'a tank, which can not hit it, drops the order: ' .. table.getn(tank:GetCommandQueue()) .. ' left, moved '
        .. apart(tank, { x + 10, 0, z + 20 }))
    flyer:Destroy()

    -- A target the first weapon can not hit but a later one can.
    x, z = site(40, 100, true)
    local cruiser = place('ues0103', 'ARMY_1', x + 20, z + 10)
    local plane = place('uea0107', 'ARMY_2', x + 20, z + 10 + far + 15)
    plane:SetCanTakeDamage(false)
    plane:SetFireState(1)
    stay = { x + 20, GetSurfaceHeight(x + 20, z + 25 + far), z + 25 + far }
    ForkThread(function()
        while not plane:BeenDestroyed() do
            IssueClearCommands({ plane })
            IssueMove({ plane }, stay)
            WaitTicks(10)
        end
    end)
    shots = count_shots(cruiser)
    IssueAttack({ cruiser }, plane)
    WaitTicks(250)
    distance = apart(cruiser, plane:GetPosition())
    gate.row(distance > main and distance <= far, 'against an aircraft the frigate stops ' .. distance .. ' away, where its anti-aircraft gun reaches')
    gate.row(shots.n > 0, 'and fires ' .. shots.n .. ' times')
    gate.done()
end)
