-- A unit with nothing to do whose weapon says AutoInitiateAttackCommand is ordered to attack
-- what that weapon finds (exe 0x005df710, 0x005dfeb9). It follows its enemy for as long as that
-- lives, and stays where that took it. Holding fire keeps it at home, any order comes first,
-- and what has no such weapon shoots from where it is.
gate.want = 11
gate.ticks = 6500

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
local function away(unit, x, z)
    local p = unit:GetPosition()
    return VDist2(p[1], p[3], x, z)
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(40)
    x, z = x + 15, z + 15
    gate.watch(x, z, 60)
    local function place(bp, army, px, pz)
        return CreateUnitHPR(bp, army, px, GetSurfaceHeight(px, pz), pz, 0, 0, 0)
    end
    local function prey(px, pz)
        local unit = place('uea0107', 'ARMY_2', px, pz)
        unit:SetCanTakeDamage(false)
        unit:SetFireState(1)
        return unit
    end
    -- Send it there, again and again: what has no order lands.
    local function go(unit, px, pz)
        unit.goes = { px, GetSurfaceHeight(px, pz), pz }
        if unit.going then return end
        unit.going = true
        ForkThread(function()
            while not unit:BeenDestroyed() do
                IssueClearCommands({ unit })
                IssueMove({ unit }, unit.goes)
                WaitTicks(20)
            end
        end)
    end

    local hunter = place('uea0102', 'ARMY_1', x, z)
    local gun = hunter:GetWeapon(1):GetBlueprint()
    local sees = gun.MaxRadius * math.max(1, gun.TrackingRadius or 1)
    WaitTicks(60)
    local home = hunter:GetPosition()
    local hx, hz = home[1], home[3]
    local target = prey(hx + sees + 40, hz)
    go(target, hx + sees + 40, hz)
    WaitTicks(60)
    gate.row(not hunter:IsUnitState('Attacking') and away(hunter, hx, hz) < 15,
        'an interceptor that sees ' .. sees .. ' far leaves one alone that is ' .. away(target, hx, hz) .. ' away')
    go(target, hx, hz)
    for _ = 1, 200 do
        if hunter:IsUnitState('Attacking') then break end
        WaitTicks(1)
    end
    gate.row(gun.AutoInitiateAttackCommand and hunter:IsUnitState('Attacking') and table.getn(hunter:GetCommandQueue()) == 1,
        'one that comes near it attacks, with ' .. table.getn(hunter:GetCommandQueue()) .. ' order')
    go(target, hx + 150, hz)
    WaitTicks(250)
    local p = target:GetPosition()
    gate.row(away(hunter, hx, hz) > 90 and away(hunter, p[1], p[3]) < 70,
        'and follows it: ' .. away(hunter, hx, hz) .. ' from home, ' .. away(hunter, p[1], p[3]) .. ' from it')
    target:Destroy()
    WaitTicks(80)
    gate.row(table.getn(hunter:GetCommandQueue()) == 0 and away(hunter, hx, hz) > 60,
        'when that is gone it has no order and is ' .. away(hunter, hx, hz) .. ' from home')
    hunter:Destroy()

    -- One that holds its fire, and one with something else to do.
    local holds, busy = place('uea0102', 'ARMY_1', x - 10, z), place('uea0102', 'ARMY_1', x + 10, z)
    holds:SetFireState(1)
    IssueMove({ busy }, { x + 10, 0, z + 120 })
    target = prey(x, z - 8)
    go(target, x, z - 8)
    local went = false
    for _ = 1, 60 do
        WaitTicks(1)
        if away(busy, x + 10, z + 120) > 20 and busy:IsUnitState('Attacking') then went = true end
    end
    gate.row(not holds:IsUnitState('Attacking') and holds:GetWeapon(1):GetCurrentTarget() == nil, 'one that holds its fire does not')
    gate.row(not went and away(busy, x + 10, z) > 30, 'nor one with an order: it is ' .. away(busy, x + 10, z) .. ' on its way')
    holds:Destroy()
    busy:Destroy()
    target:Destroy()

    -- A gunship on the ground takes off for it.
    local gunship = place('uea0203', 'ARMY_1', x, z)
    for _ = 1, 300 do
        if gunship:GetCurrentLayer() == 'Land' then break end
        WaitTicks(1)
    end
    local landed = gunship:GetCurrentLayer()
    local house = place('ueb1101', 'ARMY_2', x + 15, z)
    for _ = 1, 300 do
        if house:BeenDestroyed() or house:GetHealth() < house:GetMaxHealth() then break end
        WaitTicks(1)
    end
    gate.row(landed == 'Land' and gunship:GetCurrentLayer() == 'Air', 'a gunship on layer ' .. landed .. ' is now on ' .. gunship:GetCurrentLayer())
    gate.row(house:BeenDestroyed() or house:GetHealth() < house:GetMaxHealth(), 'and has hit the building beside it')
    gunship:Destroy()
    if not house:BeenDestroyed() then house:Destroy() end

    -- A tank has no such weapon.
    local tank = place('uel0201', 'ARMY_1', x, z)
    local wall = place('ueb1101', 'ARMY_2', x + 14, z)
    wall:SetCanTakeDamage(false)
    WaitTicks(60)
    gate.row(not tank:IsUnitState('Attacking') and tank:GetWeapon(1):GetCurrentTarget() == wall and away(tank, x, z) < 3,
        'a tank shoots from where it stands')
    tank:Destroy()
    wall:Destroy()

    -- What it finds is the unit and not its blip (0x006b398a), the order is at that
    -- (0x005dfee5), and nothing asks whether the army still knows of it (0x005e94e0): it
    -- follows one that is in nobody's sight and on nobody's radar. For a player as for a computer.
    for army, other in { 2, 1 } do
        hunter = CreateUnitHPR('uea0102', 'ARMY_' .. army, x, GetSurfaceHeight(x, z) + 10, z, 0, 0, 0)
        target = CreateUnitHPR('uea0107', 'ARMY_' .. other, x, GetSurfaceHeight(x, z - 12) + 10, z - 12, 0, 0, 0)
        target:SetCanTakeDamage(false)
        target:SetFireState(1)
        go(target, x, z - 12)
        for _ = 1, 200 do
            if hunter:IsUnitState('Attacking') then break end
            WaitTicks(1)
        end
        local attacks = hunter:IsUnitState('Attacking')
        for _, sense in { 'Vision', 'WaterVision', 'Radar', 'Sonar', 'Omni' } do hunter:DisableIntel(sense) end
        go(target, x + 150, z)
        local hidden, known = 0, 0
        for _ = 1, 260 do
            WaitTicks(1)
            if away(target, x, z) > 75 then -- the first army watches the place where it began
                hidden = hidden + 1
                if target:GetBlip(army) then known = known + 1 end
            end
        end
        p = target:GetPosition()
        gate.row(attacks and hidden > 60 and known == 0 and hunter:IsUnitState('Attacking') and away(hunter, p[1], p[3]) < 70
            and away(hunter, x, z) > 90,
            ArmyBrains[army].BrainType .. ' ' .. army .. ': it follows one nobody has known of for ' .. hidden .. ' ticks (known in ' .. known
            .. '): ' .. away(hunter, x, z) .. ' from home, ' .. away(hunter, p[1], p[3]) .. ' from it')
        hunter:Destroy()
        target:Destroy()
        WaitTicks(5)
    end
    gate.done()
end)
