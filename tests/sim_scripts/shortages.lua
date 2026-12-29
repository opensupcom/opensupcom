-- What an army grants when it has not enough (exe 0x00771b50): the thing that is shortest sets
-- the part for whoever asks for it, of both things that one asks for, so that a job short of
-- mass does not burn all its energy; who asks for the other thing alone gets that from what is
-- left. What a unit was granted is its own until it is used (0x006b1550): it serves the next
-- job at once, and goes back when it asks for nothing (0x006b146f).
gate.want = 11
gate.ticks = 6000

ForkThread(function()
    WaitTicks(60)
    local brain = ArmyBrains[1]
    local commander = brain:GetListOfUnits(categories.COMMAND, false)[1]
    brain:GiveStorage('ENERGY', 1e7)
    local sx, sz = brain:GetArmyStartPos()
    local x, z
    for d = 14, 60, 2 do
        if not x and brain:CanBuildStructureAt('ueb0101', { sx + d + 1, 0, sz + 25 }) then x, z = sx + d + 1, sz + 25 end
    end
    local function place(id, dx, dz)
        local unit = CreateUnitHPR(id, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
        WaitTicks(5)
        return unit
    end
    local function asks(unit, mass, energy)
        unit:SetConsumptionPerSecondMass(mass)
        unit:SetConsumptionPerSecondEnergy(energy)
        unit:SetConsumptionActive(mass > 0 or energy > 0)
    end
    -- The army lives on what the commander makes, a natural producer, and has none in store
    -- of what is `short`. What it uses a second of each, over `ticks`.
    local function used(mass, energy, short, ticks)
        commander:SetProductionPerSecondMass(mass)
        commander:SetProductionPerSecondEnergy(energy)
        commander:SetProductionActive(true)
        for name in { MASS = true, ENERGY = true } do
            if short[name] then brain:TakeResource(name, 1e9) else brain:GiveResource(name, 1e7) end
        end
        local sum = { MASS = 0, ENERGY = 0 }
        for tick = -10, ticks do
            local had = { MASS = brain:GetEconomyStored('MASS'), ENERGY = brain:GetEconomyStored('ENERGY') }
            WaitTicks(1)
            for name in sum do
                if tick > 0 then sum[name] = sum[name] + had[name] + brain:GetEconomyIncome(name) - brain:GetEconomyStored(name) end
                if not short[name] and brain:GetEconomyStored(name) < 300 then brain:GiveResource(name, 1e7) end
            end
        end
        return sum.MASS * 10 / ticks, sum.ENERGY * 10 / ticks
    end
    local function near(a, b) return math.abs(a - b) < 0.02 * b end

    -- One that asks for 20 mass and 200 energy, and a radar that asks for 50 energy. (Neither
    -- is one whose own script minds.)
    local both, radar = place('ueb1101', -6, 0), place('ueb1101', -6, 4)
    for _, unit in { both, radar } do unit:SetProductionActive(false) end
    asks(both, 20, 200)
    asks(radar, 0, 50)
    local function shares() return both:GetResourceConsumed(), radar:GetResourceConsumed() end
    local mass, energy = used(10, 0, { MASS = true }, 40)
    local a, b = shares()
    gate.row(near(a, 0.5) and b == 1 and near(mass, 10) and near(energy, 150), 'short of mass: the job has ' .. a .. ', the radar ' .. b
        .. ', and they use ' .. mass .. ' mass and ' .. energy .. ' energy')
    mass, energy = used(0, 100, { ENERGY = true }, 40)
    a, b = shares()
    gate.row(near(a, 0.4) and near(b, 0.4) and near(mass, 8) and near(energy, 100), 'short of energy: the job has ' .. a .. ', the radar ' .. b
        .. ', and they use ' .. mass .. ' mass and ' .. energy .. ' energy')
    mass, energy = used(5, 150, { MASS = true, ENERGY = true }, 40)
    a, b = shares()
    gate.row(near(a, 0.25) and near(b, 1) and near(mass, 5) and near(energy, 100), 'short of both, of mass more: the job has ' .. a .. ', the radar ' .. b
        .. ', and they use ' .. mass .. ' mass and ' .. energy .. ' energy')
    -- The same while the army pays for something in full, bit by bit.
    local event = CreateEconomyEvent(commander, 1000, 0, 100)
    mass, energy = used(10, 0, { MASS = true }, 40)
    a, b = shares()
    gate.row(near(a, 0.5) and b == 1 and near(mass, 10) and near(energy, 160), 'and with an event of 10 energy a second beside them: ' .. a .. ', '
        .. b .. ', ' .. mass .. ' and ' .. energy)
    RemoveEconomyEvent(commander, event)
    both:Destroy()
    radar:Destroy()

    -- Three of a kind from one factory. The first is begun, given to and worked on; for the
    -- others there is what the one before has left.
    local hall = place('ueb0101', 0, 0)
    local tank = __blueprints.uel0201.Economy
    local rate = 0.05
    hall:SetBuildRate(tank.BuildTime * rate * 10)
    local seen, last, spent, free = {}, nil, 0, 0
    commander:SetProductionPerSecondMass(0)
    commander:SetProductionPerSecondEnergy(0)
    brain:GiveResource('MASS', 1e7)
    brain:GiveResource('ENERGY', 1e7)
    IssueBuildFactory({ hall }, 'uel0201', 3)
    for _ = 1, 600 do
        WaitTicks(1)
        if brain:GetEconomyStored('MASS') < 400 then brain:GiveResource('MASS', 1e7) end
        local job = hall.UnitBeingBuilt
        if job and not job:BeenDestroyed() and job ~= last then
            last = job
            table.insert(seen, { job:GetFractionComplete() })
        elseif last and seen[1] and table.getn(seen[table.getn(seen)]) < 4 then
            table.insert(seen[table.getn(seen)], last:GetFractionComplete())
        end
        if table.getn(hall:GetCommandQueue()) == 0 then break end
    end
    local function text(list) return list and table.concat(list, ', ') or 'nothing' end
    local first, second, third = seen[1], seen[2], seen[3]
    gate.row(first and first[1] == 0 and first[2] == 0 and near(first[3], rate), 'the first of three tanks, beat by beat: ' .. text(first))
    gate.row(second and second[1] == 0 and near(second[2], rate), 'the second: ' .. text(second))
    gate.row(third and third[1] == 0 and near(third[2], rate), 'the third: ' .. text(third))

    -- What a job costs, with enough and in a shortage: what was worked on it, to a beat or two.
    local function cost(income, ticks)
        local short = income > 0
        if short then brain:TakeResource('MASS', 1e9) else brain:GiveResource('MASS', 1e7) end
        brain:GiveResource('ENERGY', 1e7)
        commander:SetProductionPerSecondMass(income)
        WaitTicks(3)
        IssueBuildFactory({ hall }, 'uel0201', 1)
        local mass, energy, n = 0, 0, 0
        for tick = 1, ticks do
            local m, e = brain:GetEconomyStored('MASS'), brain:GetEconomyStored('ENERGY')
            WaitTicks(1)
            mass = mass + m + brain:GetEconomyIncome('MASS') - brain:GetEconomyStored('MASS')
            energy = energy + e + brain:GetEconomyIncome('ENERGY') - brain:GetEconomyStored('ENERGY')
            if hall:IsUnitState('Building') then n = n + 1 end
            if tick > 5 and table.getn(hall:GetCommandQueue()) == 0 then break end
        end
        return mass, energy, n
    end
    WaitTicks(20)
    local m, e, n = cost(0, 400)
    local beat = 1 / 20
    gate.row(math.abs(m / tank.BuildCostMass - 1) < 1.1 * beat and math.abs(e / tank.BuildCostEnergy - 1) < 1.1 * beat,
        'a tank costs ' .. m .. ' mass of ' .. tank.BuildCostMass .. ' and ' .. e .. ' energy of ' .. tank.BuildCostEnergy .. ' in ' .. n .. ' ticks')
    local asked = tank.BuildCostMass * rate * 10
    m, e, n = cost(asked / 4, 600)
    gate.row(n > 70 and math.abs(m / tank.BuildCostMass - 1) < 1.1 * beat and math.abs(e / tank.BuildCostEnergy - 1) < 1.1 * beat,
        'and with a quarter of the mass ' .. m .. ' and ' .. e .. ' in ' .. n .. ' ticks')

    -- A pause gives back what was granted, and the work goes on at once after it.
    brain:GiveResource('MASS', 1e7)
    IssueBuildFactory({ hall }, 'uel0201', 1)
    WaitTicks(10)
    local job = hall.UnitBeingBuilt
    hall:SetPaused(true)
    WaitTicks(5)
    local held = job:GetFractionComplete()
    hall:SetPaused(false)
    WaitTicks(1)
    local after = job:GetFractionComplete()
    gate.row(near(after - held, rate), 'on the beat after a pause it goes on from ' .. held .. ' to ' .. after)

    -- The dead ask for nothing and make nothing.
    IssueClearCommands({ hall })
    local plant = place('ueb1101', -6, 0)
    commander:SetProductionPerSecondMass(0)
    WaitTicks(5)
    local before = brain:GetEconomyIncome('ENERGY')
    plant:SetProductionActive(true)
    plant:Kill()
    plant:SetProductionActive(true)
    WaitTicks(2)
    gate.row(before > 0 and brain:GetEconomyIncome('ENERGY') == 0, 'a generator makes ' .. before * 10 .. ' a second, and dead ' .. brain:GetEconomyIncome('ENERGY') * 10)
    gate.done()
end)
