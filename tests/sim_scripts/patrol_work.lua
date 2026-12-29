-- A patrol and an attack-move are the same task (exe 0x0060f9c0). Every seven ticks it looks
-- for an enemy beside its way, as wide as the unit looks out, and goes for it; an engineer
-- looks for something to reclaim, or to mend while the stores are nearly full (0x00622c00,
-- 0x00622490).
gate.want = 14
gate.ticks = 9000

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
    local brain = ArmyBrains[1]
    local x, z = site(80)
    local rock, tree -- one that holds mass, and one that holds energy only
    for _, prop in GetReclaimablesInRect(Rect(0, 0, 1024, 1024)) do
        local bp = IsProp(prop) and EntityCategoryContains(categories.RECLAIMABLE, prop) and prop:GetBlueprint()
        if bp and bp.Economy then
            local mass, energy = bp.Economy.ReclaimMassMax or 0, bp.Economy.ReclaimEnergyMax or 0
            if mass > 0 then rock = rock or bp.BlueprintId elseif energy > 0 then tree = tree or bp.BlueprintId end
        end
    end
    for _, prop in GetReclaimablesInRect(Rect(x - 40, z - 40, x + 120, z + 120)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(60)
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function until_true(ticks, test)
        for tick = 1, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
        return test() and ticks
    end
    local function away(unit, dx, dz)
        local at = unit:GetPosition()
        return math.sqrt((at[1] - x - dx) * (at[1] - x - dx) + (at[3] - z - dz) * (at[3] - z - dz))
    end
    -- A stone of half a second.
    local function stone(dx, dz, what)
        local prop = CreatePropHPR(what or rock, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
        prop.GetReclaimCosts = function() return 0.5, 0, 1 end
        prop.MaxMassReclaim, prop.MassReclaim = 1, 1
        prop.MaxEnergyReclaim, prop.EnergyReclaim = 0, 0
        return prop
    end
    local function empty()
        brain:TakeResource('Mass', brain:GetEconomyStored('MASS'))
        brain:TakeResource('Energy', brain:GetEconomyStored('ENERGY'))
    end
    local function looks_out(unit)
        local bp = unit:GetBlueprint()
        return bp.AI and bp.AI.GuardScanRadius or 25
    end

    -- An engineer on an attack-move clears what lies beside its way, and gets
    -- where it was sent.
    local engineer = place('uel0105', 'ARMY_1', 5, 40)
    WaitTicks(3)
    local wide = looks_out(engineer)
    empty()
    local near, far = stone(20, 40 + wide - 4), stone(20, 40 - wide - 6)
    IssueAggressiveMove({ engineer }, spot(35, 40))
    local tick = until_true(400, function() return near:BeenDestroyed() end)
    gate.row(tick, 'on an attack-move it reclaims a stone ' .. wide - 4 .. ' off its way: ' .. tostring(tick))
    tick = until_true(400, function() return table.getn(engineer:GetCommandQueue()) == 0 end)
    gate.row(tick and away(engineer, 35, 40) < 4 and not far:BeenDestroyed(),
        'it arrives ' .. away(engineer, 35, 40) .. ' off, and leaves what lies beyond ' .. wide)
    far:Destroy()

    -- With full stores it mends instead.
    local function fill()
        brain:GiveResource('Mass', 100000)
        brain:GiveResource('Energy', 100000)
    end
    fill()
    near = stone(30, 45)
    local hurt, scratched = place('ueb1101', 'ARMY_1', 20, 50), place('ueb1101', 'ARMY_1', 20, 32)
    WaitTicks(3)
    hurt:SetHealth(hurt, hurt:GetMaxHealth() * 0.6)
    scratched:SetHealth(scratched, scratched:GetMaxHealth() * 0.95)
    -- Buildings mend themselves a little; what counts is who works on them.
    local mended, mended_other
    IssuePatrol({ engineer }, spot(5, 40))
    IssuePatrol({ engineer }, spot(35, 40))
    for _ = 1, 500 do
        fill()
        if engineer:IsUnitState('Repairing') then
            if engineer:GetFocusUnit() == hurt then mended = true else mended_other = true end
        end
        WaitTicks(1)
    end
    gate.row(mended and hurt:GetHealth() >= hurt:GetMaxHealth(), 'with full stores a patrol mends: ' .. hurt:GetHealth() .. ' of ' .. hurt:GetMaxHealth())
    gate.row(not mended_other, 'but not what has more than nine tenths')
    gate.row(not near:BeenDestroyed(), 'and lets the stones lie')
    empty()
    tick = until_true(400, function() return near:BeenDestroyed() end)
    gate.row(tick, 'until there is room for them again: ' .. tostring(tick))
    gate.row(table.getn(engineer:GetCommandQueue()) == 2 and until_true(400, function() return away(engineer, 5, 40) < 6 end),
        'the patrol goes on')
    -- With room for mass only it takes what holds mass.
    empty()
    brain:GiveResource('Energy', 100000)
    local wood = stone(20, 36, tree)
    near = stone(20, 44)
    tick = until_true(400, function() brain:GiveResource('Energy', 100000) return near:BeenDestroyed() end)
    for _ = 1, 100 do brain:GiveResource('Energy', 100000) WaitTicks(1) end
    gate.row(tick and not wood:BeenDestroyed(), 'with energy to spare it takes a stone and leaves a tree: ' .. tostring(tick))
    wood:Destroy()
    engineer:Destroy()
    hurt:Destroy()
    scratched:Destroy()

    -- A commander works on patrol and not on an attack-move.
    local acu = place('uel0001', 'ARMY_1', 5, 40)
    WaitTicks(3)
    empty()
    near = stone(20, 46)
    IssueAggressiveMove({ acu }, spot(35, 40))
    until_true(600, function() return table.getn(acu:GetCommandQueue()) == 0 end)
    gate.row(away(acu, 35, 40) < 4 and not near:BeenDestroyed(), 'a commander on an attack-move passes by')
    IssuePatrol({ acu }, spot(5, 40))
    tick = until_true(400, function() return near:BeenDestroyed() end)
    gate.row(tick, 'and on patrol it does not: ' .. tostring(tick))
    acu:Destroy()

    -- Whoever can shoot stops to fight. The building does not shoot back.
    local function sent(how, what)
        local tank = place('uel0201', 'ARMY_1', 5, 40)
        local target = place('ueb1101', 'ARMY_2', 30, 40 + 10)
        WaitTicks(3)
        how({ tank }, spot(75, 40))
        local gone = until_true(1500, function() return target:BeenDestroyed() or target:IsDead() or away(tank, 75, 40) < 4 end)
        local killed = target:BeenDestroyed() or target:IsDead()
        local at = away(tank, 5, 40)
        local arrived = until_true(900, function() return away(tank, 75, 40) < 4 end)
        if not target:BeenDestroyed() then target:Destroy() end
        tank:Destroy()
        return killed, at, arrived
    end
    local killed, at, arrived = sent(IssueAggressiveMove)
    gate.row(killed and at < 60 and arrived, 'a tank on an attack-move kills it ' .. at .. ' on its way, and arrives')
    killed, at = sent(IssuePatrol)
    gate.row(killed and at < 60, 'on patrol it kills it ' .. at .. ' on its way')
    killed, at, arrived = sent(IssueMove)
    gate.row(not killed and arrived, 'a move does not stop for it: ' .. at)

    -- A guard goes for who comes near, FAF's no farther than it can shoot.
    local ward = place('ueb1101', 'ARMY_1', 40, 40)
    local tank = place('uel0201', 'ARMY_1', 40, 45)
    local radar = place('ueb3101', 'ARMY_1', 60, 20)
    WaitTicks(3)
    IssueGuard({ tank }, ward)
    WaitTicks(60)
    local from = tank:GetPosition()
    local target = place('ueb1101', 'ARMY_2', from[1] - x, from[3] - z + 22)
    local faf = tank.Blueprint ~= nil
    tick = until_true(300, function() return tank:IsUnitState('Attacking') end)
    gate.row((faf and not tick) or (not faf and tick), 'a guard and an enemy 22 off (' .. (faf and 'FAF' or 'vanilla') .. '): ' .. tostring(tick))
    target:Destroy()
    radar:Destroy()
    gate.done()
end)
