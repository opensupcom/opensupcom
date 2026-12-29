-- An economy event is paid for. Weapon charge, overcharge, teleport and pod rebuilds all price
-- themselves with one. It takes its amount from the army in equal parts over its time, waits
-- when the army cannot pay, tells the script's progress function how far it is, and its handle
-- never names another.
gate.want = 14
gate.ticks = 6000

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
    local sx, sz = brain:GetArmyStartPos()
    local commander = brain:GetListOfUnits(categories.COMMAND, false)[1]
    WaitTicks(60)
    IssueClearCommands({ commander })
    local function stored(kind) return brain:GetEconomyStored(kind) end
    local function near(a, b, slack) return math.abs(a - b) <= (slack or 0.5) end
    local function empty(kind, left) brain:TakeResource(kind, math.max(0, stored(kind) - left)) end

    -- What the army has gained and spent since `start`, beside its income.
    local function meter(kind)
        local before, tick = stored(kind), GetGameTick()
        local income = brain:GetEconomyIncome(kind)
        return function() return before + income * (GetGameTick() - tick) - stored(kind) end
    end

    -- An event of 2 seconds that the army can pay.
    empty('ENERGY', 1500)
    empty('MASS', 200)
    WaitTicks(2)
    local energy, mass = meter('ENERGY'), meter('MASS')
    local heard, who = {}, nil
    local began, woken = GetGameTick(), nil
    local first = CreateEconomyEvent(commander, 500, 60, 2, function(self, progress)
        who = self
        table.insert(heard, progress)
    end)
    ForkThread(function()
        WaitFor(first)
        woken = GetGameTick()
    end)
    WaitTicks(11)
    gate.row(near(energy(), 250, 26) and not EconomyEventIsDone(first),
        'half way it has taken ' .. energy() .. ' energy of 500')
    WaitTicks(20)
    gate.row(near(energy(), 500) and near(mass(), 60),
        'it took ' .. energy() .. ' energy and ' .. mass() .. ' mass, 500 and 60 asked')
    gate.row(EconomyEventIsDone(first) and woken and math.abs(woken - began - 20) <= 2,
        'it is done and the thread that waited went on after ' .. tostring(woken and woken - began) .. ' ticks of 20')
    local rising = true
    for i = 2, table.getn(heard) do rising = rising and heard[i] > heard[i - 1] end
    gate.row(table.getn(heard) == 20 and rising and heard[20] == 1 and who == commander,
        'the progress function ran ' .. table.getn(heard) .. ' times for the unit, last with ' .. tostring(heard[table.getn(heard)]))

    -- A finished event whose handle is still held, and a new one after it.
    local second = CreateEconomyEvent(commander, 100, 0, 3)
    WaitTicks(1)
    RemoveEconomyEvent(commander, first)
    WaitTicks(1)
    gate.row(EconomyEventIsDone(first) and not EconomyEventIsDone(second),
        'removing the finished one leaves the running one alone')
    local third = CreateEconomyEvent(commander, 100, 0, 3)
    RemoveEconomyEvent(commander, first)
    RemoveEconomyEvent(commander, first)
    WaitTicks(5)
    gate.row(not EconomyEventIsDone(second) and not EconomyEventIsDone(third),
        'and so does removing it again')
    local charged = meter('ENERGY')
    RemoveEconomyEvent(commander, second)
    RemoveEconomyEvent(commander, third)
    WaitTicks(5)
    gate.row(EconomyEventIsDone(second) and near(charged(), 0), 'a removed event takes no more')

    -- The same price from an army that cannot pay it in time.
    empty('ENERGY', 0)
    WaitTicks(1)
    local income = brain:GetEconomyIncome('ENERGY')
    local short = meter('ENERGY')
    local from = GetGameTick()
    local dear = CreateEconomyEvent(commander, income * 60, 0, 1)
    WaitFor(dear)
    local took = GetGameTick() - from
    gate.row(took >= 58 and took <= 64, 'sixty ticks of income asked in one second take ' .. took .. ' ticks')
    WaitTicks(1)
    gate.row(near(short(), income * 60, income * 3), 'and cost ' .. short() .. ' of ' .. income * 60)

    -- A shipped gun that charges before its first shot, at a target its army sees.
    local x, z = site(60)
    for _, prop in GetReclaimablesInRect(Rect(x, z, x + 60, z + 60)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    gate.watch(x + 56, z + 30, 10)
    local function gun(store)
        empty('ENERGY', 0)
        brain:GiveResource('ENERGY', store)
        WaitTicks(3) -- what is given is income of one tick
        local function place(bp, army, dx)
            return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + 30), z + 30, 0, 0, 0)
        end
        local unit, prey = place('ueb2303', 'ARMY_1', 2), place('ueb1101', 'ARMY_2', 56) -- no gun takes a wall by itself
        prey:SetCanTakeDamage(false)
        local weapon, shot = unit:GetWeaponByLabel('MainGun'), nil
        local shipped = weapon.CreateProjectile
        weapon.CreateProjectile = function(self, bone)
            shot = shot or GetGameTick()
            return shipped(self, bone)
        end
        local spent, start = meter('ENERGY'), GetGameTick()
        for _ = 1, 1500 do
            if shot then break end
            WaitTicks(1)
        end
        local paid, price = spent(), weapon:GetWeaponEnergyRequired()
        local time = price / weapon:GetBlueprint().EnergyDrainPerSecond * 10
        local wait = shot and shot - start
        unit:Destroy()
        prey:Destroy()
        WaitTicks(5)
        return wait, paid, price, time
    end
    local wait, paid, price, time = gun(1500)
    -- The charge for the second shot starts in the tick of the first.
    gate.row(wait and paid > price - 0.5 and paid < price + 1.5 * price / time, 'ueb2303 paid ' .. paid .. ' of ' .. price .. ' before its first shot')
    gate.row(wait and wait >= time, 'which came after ' .. tostring(wait) .. ' ticks, its charge takes ' .. time)
    local late = gun(0)
    gate.row(late and late > wait and late >= price / income, 'without energy in store it came after ' .. tostring(late))
    gate.row(late and late <= price / income + wait - time + 30, 'and no later than its income allows')

    -- An overcharge: vanilla charges the weapon, FAF pays when the shot lands.
    local function place(bp, army, dx)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + 30), z + 30, 0, 0, 0)
    end
    local acu = place('ual0001', 'ARMY_1', 5)
    WaitTicks(60)
    brain:GiveResource('ENERGY', 100000)
    WaitTicks(5)
    local prey = place('uel0303', 'ARMY_2', 20)
    local least = stored('ENERGY')
    local full = least
    IssueOverCharge({ acu }, prey)
    for _ = 1, 60 do
        WaitTicks(1)
        least = math.min(least, stored('ENERGY'))
    end
    gate.row(full - least > acu:GetWeaponByLabel('OverCharge'):GetBlueprint().EnergyRequired / 2,
        'an overcharge took the store from ' .. full .. ' to ' .. least)
    gate.done()
end)
