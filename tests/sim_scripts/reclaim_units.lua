-- The scripts say what a thing is worth and how long it takes to reclaim it, and an army gets
-- the part of it that really went (exe 0x00625ad0). Units can be reclaimed: they are taken
-- apart first, which brings in nothing, and then it is their wreck. And both sides hear of it.
gate.want = 18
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
    local x, z = site(60)
    local rock
    for _, prop in GetReclaimablesInRect(Rect(0, 0, 1024, 1024)) do
        if IsProp(prop) and prop.MaxMassReclaim and prop.MaxMassReclaim > 0 then
            rock = prop:GetBlueprint().BlueprintId
            break
        end
    end
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 65, z + 65)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(60)
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function stone(dx, dz)
        return CreatePropHPR(rock, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    -- Room for it, and nothing else may come in.
    brain:GiveStorage('Mass', 100000)
    for _, unit in brain:GetListOfUnits(categories.ALLUNITS, false) do unit:SetProductionActive(false) end
    local function mass() return brain:GetEconomyStored('MASS') end
    local function near(a, b, off) return math.abs(a - b) <= (off or 0.02) * math.max(1, math.abs(b)) end
    local heard = {}
    local function name(thing)
        if not thing then return 'nothing' end
        return IsUnit(thing) and 'unit' or 'prop'
    end
    local function listen(who, names)
        for _, event in names do
            local key, shipped = event, who[event]
            who[key] = function(self, a, b)
                table.insert(heard, key .. ' ' .. name(a))
                return shipped(self, a, b)
            end
        end
    end
    local function said() local text = table.concat(heard, ', ') heard = {} return text end
    local function wait(ticks, test)
        for tick = 1, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
        return test() and ticks
    end
    -- An engineer of its own for every case, that costs and makes nothing.
    local function worker(dx, dz)
        local unit = place('uel0105', 'ARMY_1', dx, dz)
        unit:SetProductionActive(false)
        listen(unit, { 'OnStartReclaim', 'OnStopReclaim' })
        return unit
    end
    -- What a script says a prop is worth: seconds, energy, mass.
    local asked = 0
    local function worth(prop, seconds, value)
        prop.GetReclaimCosts = function()
            asked = asked + 1
            return seconds, 0, value
        end
        prop.MaxMassReclaim, prop.MassReclaim = value, value
        prop.MaxEnergyReclaim, prop.EnergyReclaim = 0, 0
        return prop
    end

    -- A stone worth 300 that takes six seconds.
    local one = worker(3, 3)
    local target = worth(stone(6, 3), 6, 300)
    WaitTicks(3)
    said()
    local before = mass()
    IssueReclaim({ one }, target)
    wait(60, function() return target:GetFractionComplete() < 1 end)
    local went = 1 - target:GetFractionComplete()
    asked = 0
    local ticks = wait(200, function() return target:BeenDestroyed() end)
    WaitTicks(3)
    gate.row(ticks and near(went, 1 / 60) and math.abs(ticks - 60) <= 1,
        'six seconds of it are 60 ticks: ' .. went .. ' on the first, ' .. tostring(ticks) .. ' more')
    gate.row(near(mass() - before, 300), 'worth 300, brought in ' .. mass() - before)
    gate.row(asked == 0, 'a prop is priced once: asked again ' .. asked .. ' times')
    local text = said()
    gate.row(text == 'OnStartReclaim prop, OnStopReclaim nothing', 'the engineer hears: ' .. text)

    -- Two of them, one by helping the other.
    local two = worker(3, 6)
    target = worth(stone(6, 5), 20, 1000)
    WaitTicks(3)
    before = mass()
    IssueReclaim({ one }, target)
    IssueGuard({ two }, one)
    ticks = wait(400, function() return target:BeenDestroyed() end)
    WaitTicks(3)
    gate.row(ticks and ticks < 180 and near(mass() - before, 1000),
        'two of them take ' .. tostring(ticks) .. ' ticks instead of 200 and bring in ' .. mass() - before .. ' of 1000')
    IssueClearCommands({ two })

    -- What has been shot at is worth less.
    target = worth(stone(6, 3), 3, 400)
    WaitTicks(3)
    target:SetHealth(nil, target:GetMaxHealth() * 0.5)
    before = mass()
    IssueReclaim({ one }, target)
    wait(100, function() return target:BeenDestroyed() end)
    WaitTicks(3)
    gate.row(near(mass() - before, 200), 'half shot to pieces: ' .. mass() - before .. ' of 400')

    -- It is told when it has to stop, and keeps what it has.
    target = worth(stone(6, 3), 20, 1000)
    WaitTicks(3)
    before = mass()
    said()
    IssueReclaim({ one }, target)
    wait(60, function() return target:GetFractionComplete() < 0.9 end)
    IssueClearCommands({ one })
    WaitTicks(3)
    text = said()
    gate.row(text == 'OnStartReclaim prop, OnStopReclaim prop', 'called away it hears: ' .. text)
    gate.row(near(mass() - before, 1000 * (1 - target:GetFractionComplete())),
        'and has brought in ' .. mass() - before .. ' for ' .. 1 - target:GetFractionComplete() .. ' of it')

    -- A pause: FAF's engine stops the reclaim, retail's does not look.
    IssueReclaim({ one }, target)
    wait(60, function() return one:IsUnitState('Reclaiming') end)
    WaitTicks(5)
    local faf = one.Blueprint ~= nil
    one:SetPaused(true)
    WaitTicks(2)
    before = target:GetFractionComplete()
    WaitTicks(10)
    went = before - target:GetFractionComplete()
    gate.row((faf and went == 0) or (not faf and went > 0),
        'paused for ten ticks (' .. (faf and 'FAF' or 'vanilla') .. '): ' .. went .. ' of it went')
    one:SetPaused(false)
    WaitTicks(5)
    gate.row(target:GetFractionComplete() < before, 'and then it goes on')
    IssueClearCommands({ one })
    target:Destroy()

    -- A tank of one's own. It loses its health, brings in nothing, and leaves a
    -- wreck; the wreck is what is worth something.
    local function take_apart(victim, what)
        listen(victim, { 'OnReclaimed' })
        local bp = victim:GetBlueprint()
        WaitTicks(3)
        local wreck
        local shipped = victim.CreateWreckageProp
        victim.CreateWreckageProp = function(self, overkill)
            wreck = shipped(self, overkill)
            return wreck
        end
        said()
        before = mass()
        IssueReclaim({ one }, victim)
        local hurt = wait(200, function() return victim:GetHealth() < victim:GetMaxHealth() end)
        WaitTicks(5)
        local meanwhile = mass() - before
        local gone = wait(1500, function() return victim:BeenDestroyed() end)
        gate.row(hurt and meanwhile == 0 and gone and wreck and not wreck:BeenDestroyed(),
            what .. ' is taken apart: health went ' .. tostring(hurt) .. ', brought in ' .. meanwhile
            .. ', gone ' .. tostring(gone) .. ', wreck ' .. tostring(wreck ~= nil))
        if not wreck then said() return end
        local _, _, value = one:GetReclaimCosts(wreck)
        value = value * wreck:GetHealth() / wreck:GetMaxHealth()
        wait(1500, function() return wreck:BeenDestroyed() end)
        WaitTicks(3)
        text = said()
        gate.row(wreck:BeenDestroyed() and value > 0 and near(mass() - before, value),
            what .. ': its wreck was worth ' .. value .. ' and brought in ' .. mass() - before)
        gate.row(text == 'OnStartReclaim unit, OnReclaimed unit, OnStopReclaim nothing', what .. ': they hear ' .. text)
    end
    one:SetBuildRate(60)
    take_apart(place('uel0201', 'ARMY_1', 7, 3), 'a tank')
    take_apart(place('ueb1101', 'ARMY_2', 9, 3), 'an enemy power plant')

    -- A building that nobody has finished gives back what went into it; one that
    -- somebody is building right now cannot be touched.
    local builder = place('uel0105', 'ARMY_1', 25, 10)
    builder:SetBuildRate(1)
    WaitTicks(3)
    IssueBuildMobile({ builder }, { x + 30, GetSurfaceHeight(x + 30, z + 10), z + 10 }, 'ueb1101', {})
    wait(100, function() return builder.UnitBeingBuilt end)
    local built = builder.UnitBeingBuilt
    WaitTicks(5)
    said()
    IssueClearCommands({ one })
    IssueReclaim({ one }, built)
    WaitTicks(5)
    text = said()
    gate.row(table.getn(one:GetCommandQueue()) == 0 and text == '', 'while it is being built the order comes to nothing: ' .. text)
    builder:SetBuildRate(60)
    wait(200, function() return built:GetFractionComplete() > 0.5 end)
    IssueClearCommands({ builder })
    WaitTicks(3)
    local economy = built:GetBlueprint().Economy
    local worth_now = built:GetFractionComplete() * economy.BuildCostMass
    before = mass()
    IssueReclaim({ one }, built)
    -- What nobody builds on falls to pieces meanwhile.
    local ticks = 0
    wait(400, function() ticks = ticks + 1 return built:BeenDestroyed() end)
    WaitTicks(3)
    local lost = ticks * 0.1 / math.max(economy.BuildCostEnergy, economy.BuildCostMass, economy.BuildTime) * economy.BuildCostMass
    local got = mass() - before
    gate.row(built:BeenDestroyed() and got > 0 and (near(got, worth_now) or got < worth_now) and (near(got, worth_now - lost) or got > worth_now - lost),
        'an unfinished power plant holds ' .. worth_now .. ' and gives ' .. got .. ', having lost ' .. lost .. ' at most')
    gate.done()
end)
