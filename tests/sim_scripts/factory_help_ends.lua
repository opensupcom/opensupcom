-- What else a factory does while its order is to help another: it upgrades like any other and
-- at the same price; when the other is gone it finishes the unit it has begun and only then
-- forgets the order (exe 0x0061ae57); and one that can move helps with nobody's list, but goes
-- along and fights (0x0061819a: the Fatboy and the carriers of vanilla; FAF's have a factory
-- apart).
gate.want = 12
gate.ticks = 5000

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
    local x, z = site(80)
    local brain = ArmyBrains[1]
    ForkThread(function()
        while true do
            brain:GiveResource('MASS', 2000)
            brain:GiveResource('ENERGY', 20000)
            WaitTicks(5)
        end
    end)
    WaitTicks(30)
    local function place(bp, dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', x + dx + 0.5, GetSurfaceHeight(x + dx, z + dz), z + dz + 0.5, 0, 0, 0)
    end
    local function within(ticks, test)
        for tick = 1, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local one, two, alone = place('ueb0101', 10, 10), place('ueb0101', 10, 30), place('ueb0101', 10, 50)
    local faf = one.Blueprint ~= nil
    WaitTicks(5)

    local better = one:GetBlueprint().General.UpgradesTo
    IssueFactoryAssist({ two }, one)
    IssueUpgrade({ two, alone }, better)
    WaitTicks(15)
    gate.row(two:IsUnitState('Upgrading') and two:IsUnitState('Guarding') and alone:IsUnitState('Upgrading'),
        'one that helps upgrades to ' .. better .. ', and its scripts know')
    local mass, energy = two:GetConsumptionPerSecondMass(), two:GetConsumptionPerSecondEnergy()
    gate.row(mass > 0 and mass == alone:GetConsumptionPerSecondMass() and energy == alone:GetConsumptionPerSecondEnergy(),
        'for the same price as one that does not: ' .. mass .. ' and ' .. alone:GetConsumptionPerSecondMass())
    two:SetBuildRate(1000)
    alone:SetBuildRate(1000)
    gate.row(within(900, function() return two:BeenDestroyed() and alone:BeenDestroyed() end), 'both are done')
    WaitTicks(5)
    local new
    for _, unit in GetUnitsInRect(Rect(x + 6, z + 26, x + 15, z + 35)) or {} do
        if unit:GetUnitId() == better then new = unit end
    end
    gate.row(new and new:IsUnitState('Guarding') and new:GetGuardedUnit() == one, 'and what it became goes on helping')

    IssueBuildFactory({ one }, 'uel0201', 5)
    gate.row(within(200, function()
        local unit = new.UnitBeingBuilt
        return unit and new:IsUnitState('Building') and unit:GetFractionComplete() > 0.1
    end), 'it has a unit of the other\'s list on its pad')
    local unit = new.UnitBeingBuilt
    one:Kill()
    gate.row(within(100, function() return one:BeenDestroyed() end), 'the other is gone')
    WaitTicks(3)
    gate.row(not unit:BeenDestroyed() and new:IsUnitState('Building'), 'the unit stays: ' .. (unit:BeenDestroyed() and 'gone' or unit:GetFractionComplete()))
    gate.row(within(900, function() return unit:BeenDestroyed() or unit:GetFractionComplete() == 1 end) and not unit:BeenDestroyed(),
        'and is finished')
    WaitTicks(60)
    gate.row(table.getn(new:GetCommandQueue()) == 0 and not new:IsUnitState('Building'), 'then there is nobody to help')

    local first, second = place('uel0401', 40, 20), place('uel0401', 40, 40)
    WaitTicks(5)
    IssueGuard({ second }, first)
    local wanted = faf and 0 or 4
    if not faf then IssueBuildFactory({ first }, 'uel0201', 4) end
    WaitTicks(40)
    gate.row(table.getn(first:GetCommandQueue()) == wanted and not second:IsUnitState('Building'), 'one that can move takes nothing from another\'s list: ' ..
        table.getn(first:GetCommandQueue()) .. ' of ' .. wanted)
    IssueClearCommands({ first })
    IssueMove({ first }, { x + 72, 0, z + 72 })
    local from = second:GetPosition()
    from = { from[1], from[3] }
    -- Not at one tick: it stands in the other's way, who does not go round it (a guard gives
    -- way to whom it guards, exe 0x006af915) but pushes it along first.
    local gone = within(600, function()
        local at = second:GetPosition()
        return VDist2(at[1], at[3], from[1], from[2]) > 8
    end)
    gate.row(gone, 'it goes along: ' .. tostring(gone))
    local at, lead = second:GetPosition(), first:GetPosition()
    gate.row(VDist2(at[1], at[3], lead[1], lead[3]) < 40, 'and stays near, ' .. VDist2(at[1], at[3], lead[1], lead[3]))
    gate.done()
end)
