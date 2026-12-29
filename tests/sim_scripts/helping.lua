-- A unit that guards another one helps with whatever that is doing, by a task of its own that
-- runs to its end (exe 0x0061ac70, Moho 0x101fda10): the upgrade of a commander, that of a
-- building, a missile, a repair, a capture.
-- Only what an engineer was told to put up, and the helper could put up itself, is Building for
-- the helper as well, and MobileBuild for its script (exe 0x00619680). All other help is a
-- repair and says so (0x0060069c). An upgrading building is Upgrading and not Building
-- (0x005fef54).
gate.want = 31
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
    local x, z = site(70)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 75, z + 75)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(60)
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    -- Stores of its own for each of the two; nothing may run short.
    place('ueb1105', 'ARMY_1', 65, 65)
    place('ueb1106', 'ARMY_1', 65, 60)
    ForkThread(function()
        while true do
            brain:GiveResource('Mass', 100000)
            brain:GiveResource('Energy', 100000)
            WaitTicks(1)
        end
    end)
    local function until_true(ticks, test)
        for tick = 1, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
        return test() and ticks
    end
    -- What its script is told that it begins.
    local function hears(unit)
        local shipped, told = unit.OnStartBuild, {}
        unit.OnStartBuild = function(self, what, order)
            table.insert(told, order)
            return shipped(self, what, order)
        end
        return told
    end
    local function state(unit)
        return (unit:IsUnitState('Building') and 'Building ' or '') .. (unit:IsUnitState('Repairing') and 'Repairing ' or '')
            .. (unit:IsUnitState('Upgrading') and 'Upgrading ' or '')
    end
    local function near(a, b, off) return math.abs(a - b) <= (off or 0.03) * math.max(0.0001, math.abs(b)) end
    -- How much of it is done in 20 ticks.
    local function pace(progress)
        local before = progress()
        WaitTicks(20)
        return progress() - before
    end
    -- The same work by one alone and with a helper as strong as it is.
    local function twice(what, unit, helper, progress)
        local alone = pace(progress)
        IssueGuard({ helper }, unit)
        local tick = until_true(100, function() return helper:IsUnitState('Repairing') or helper:IsUnitState('Building') end)
        WaitTicks(2)
        local both = pace(progress)
        gate.row(tick and alone > 0 and near(both, 2 * alone), what .. ': ' .. alone .. ' alone, ' .. both .. ' with help')
    end

    -- A commander's upgrade.
    local acu = place('uel0001', 'ARMY_1', 5, 5)
    local helper = place('uel0105', 'ARMY_1', 10, 5)
    WaitTicks(5)
    acu:SetBuildRate(10)
    helper:SetBuildRate(10)
    IssueScript({ acu }, { TaskName = 'EnhanceTask', Enhancement = 'AdvancedEngineering' })
    until_true(20, function() return acu:IsUnitState('Enhancing') and acu:GetWorkProgress() > 0 end)
    WaitTicks(3)
    twice('the upgrade of a commander', acu, helper, function() return acu.WorkProgress or acu:GetWorkProgress() end)
    gate.row(near(helper:GetConsumptionPerSecondEnergy(), acu:GetConsumptionPerSecondEnergy(), 0.1) and helper:GetConsumptionPerSecondEnergy() > 0,
        'the helper pays its share: ' .. helper:GetConsumptionPerSecondEnergy() .. ' beside ' .. acu:GetConsumptionPerSecondEnergy())
    helper:SetBuildRate(2000)
    local tick = until_true(200, function() return acu:HasEnhancement('AdvancedEngineering') end)
    WaitTicks(5)
    gate.row(tick and not acu:IsUnitState('Enhancing') and not helper:IsUnitState('Repairing')
        and not helper.WorkItem and helper:GetConsumptionPerSecondEnergy() == 0,
        'it is done after ' .. tostring(tick) .. ' ticks, and nobody is at work any more')

    -- It mends the commander when that has nothing else to do.
    helper:SetBuildRate(acu:GetBlueprint().Economy.BuildTime / 100)
    acu:SetHealth(acu, acu:GetMaxHealth() * 0.98)
    tick = until_true(20, function() return helper:IsUnitState('Repairing') end)
    gate.row(tick and helper:GetConsumptionPerSecondEnergy() > 0, 'a repair has its price: '
        .. helper:GetConsumptionPerSecondEnergy())
    tick = until_true(200, function() return acu:GetHealth() >= acu:GetMaxHealth() end)
    WaitTicks(2)
    gate.row(tick and not helper:IsUnitState('Repairing') and table.getn(helper:GetCommandQueue()) == 1, 'and it goes on guarding')
    acu:Destroy()

    -- The upgrade of a building.
    local hall = place('ueb0101', 'ARMY_1', 30, 10)
    helper:Destroy()
    helper = place('uel0105', 'ARMY_1', 24, 10)
    WaitTicks(5)
    hall:SetBuildRate(20)
    helper:SetBuildRate(20)
    IssueUpgrade({ hall }, 'ueb0201')
    until_true(50, function() return hall.UnitBeingBuilt and hall.UnitBeingBuilt:GetFractionComplete() > 0 end)
    local next_hall = hall.UnitBeingBuilt
    gate.row(state(hall) == 'Upgrading ', 'an upgrading building is ' .. state(hall))
    local told = hears(helper)
    twice('the upgrade of a building', hall, helper, function() return next_hall:GetFractionComplete() end)
    gate.row(state(helper) == 'Repairing ' and told[1] == 'Repair' and helper:GetFocusUnit() == next_hall,
        'who helps with an upgrade is ' .. state(helper) .. 'and hears ' .. tostring(told[1]))
    -- Building or Upgrading (exe 0x005926bc), and Building alone (0x0059369f).
    local halls = brain:NumCurrentlyBuilding(categories.FACTORY, categories.ALLUNITS)
    gate.row(halls == 1 and not brain:IsAnyEngineerBuilding(categories.FACTORY),
        'its army has ' .. halls .. ' at work on a factory, the building itself, and no engineer')
    hall:Destroy()
    if not next_hall:BeenDestroyed() then next_hall:Destroy() end
    helper:Destroy()

    -- One that the helper finishes is the building's all the same, and that is whom the script hears of
    -- (exe 0x006b0b52). FAF's works on the health of whom it is given: what the old one had lost comes
    -- off the new one. Vanilla's new one gets the old one's share.
    hall = place('ueb0101', 'ARMY_1', 30, 10)
    helper = place('uel0105', 'ARMY_1', 24, 10)
    WaitTicks(5)
    local most, left = hall:GetMaxHealth(), hall:GetMaxHealth() / 2
    hall:SetHealth(hall, left)
    helper:SetHealth(helper, helper:GetMaxHealth() / 2)
    hall:SetBuildRate(0.01)
    helper:SetBuildRate(4000)
    local arms = 0
    local function no_arm() arms = arms + 1 end
    hall.OnPrepareArmToBuild = no_arm
    IssueUpgrade({ hall }, 'ueb0201')
    until_true(50, function() return hall.UnitBeingBuilt end)
    next_hall = hall.UnitBeingBuilt
    local faf, ended, given, who = next_hall.IsUpgrade, {}, nil, nil
    local stops, helper_stops, finishes = hall.OnStopBuild, helper.OnStopBuild, next_hall.OnStopBeingBuilt
    helper.OnStopBuild = function(self, what, order)
        table.insert(ended, 'helper')
        return helper_stops(self, what, order)
    end
    hall.OnStopBuild = function(self, what, order)
        table.insert(ended, 'building')
        stops(self, what, order)
        given = next_hall:GetHealth()
        IssueClearCommands({ helper }) -- or it mends the new one next
    end
    next_hall.OnStopBeingBuilt = function(self, builder, layer)
        who = builder
        return finishes(self, builder, layer)
    end
    IssueGuard({ helper }, hall)
    until_true(400, function() return given end)
    WaitTicks(5)
    gate.row(who == hall, 'its helper finishes an upgrade: the script hears of ' .. (who == hall and 'the building'
        or who == helper and 'the helper' or 'nobody'))
    local text = table.concat(ended, ' ')
    -- Vanilla's script leaves the new one hurt, and the helper mends it until the building is through.
    gate.row(text == 'helper building' or text == 'building helper', 'and each of the two ends its work once: ' .. text)
    local full = next_hall:GetMaxHealth()
    local due = faf and full - (most - left) or full * left / most
    gate.row(given and near(given, due, 0.01), 'it had ' .. left .. ' of ' .. most .. ', the new one has ' .. tostring(given)
        .. ' of ' .. full .. ', expected ' .. due)
    gate.row(near(helper:GetHealth(), helper:GetMaxHealth() / 2, 0.05), 'the helper has as much as before: ' .. helper:GetHealth())
    if not next_hall:BeenDestroyed() then next_hall:Destroy() end
    helper:Destroy()

    -- A missile.
    local silo = place('ueb2108', 'ARMY_1', 45, 10)
    silo:SetAutoMode(false)
    helper = place('uel0105', 'ARMY_1', 41, 10)
    WaitTicks(5)
    helper:SetBuildRate(silo:GetBuildRate())
    IssueSiloBuildTactical({ silo })
    until_true(10, function() return silo:IsUnitState('SiloBuildingAmmo') end)
    gate.row(silo:IsUnitState('SiloBuildingAmmo'), 'a silo says that it builds a missile')
    WaitTicks(3)
    twice('a missile', silo, helper, function() return silo:GetWorkProgress() end)
    helper:SetBuildRate(4000)
    tick = until_true(400, function() return silo:GetTacticalSiloAmmoCount() == 1 end)
    WaitTicks(10)
    gate.row(tick and silo:GetTacticalSiloAmmoCount() == 1 and not silo:IsUnitState('SiloBuildingAmmo')
        and not helper:IsUnitState('Repairing'), 'one missile after ' .. tostring(tick) .. ' ticks, and it lets go')
    if silo.GiveNukeSiloBlocks then -- FAF's engine takes them
        IssueSiloBuildTactical({ silo })
        IssueClearCommands({ helper })
        WaitTicks(5)
        moho.unit_methods.GiveNukeSiloAmmo(silo, math.floor(5 * silo.SiloProjectile.Economy.BuildTime / silo:GetBuildRate()), true)
        WaitTicks(2)
        gate.row(near(silo:GetWorkProgress(), 0.5, 0.1) and silo:GetTacticalSiloAmmoCount() == 1 and silo:GetNukeSiloAmmoCount() == 0,
            'half a missile is given: ' .. silo:GetWorkProgress() .. ', ' .. silo:GetNukeSiloAmmoCount() .. ' whole ones')
    else
        gate.row(true, 'vanilla gives no half missiles')
    end
    silo:Destroy()
    helper:Destroy()

    -- A repair, and a capture.
    local wreckish = place('ueb1101', 'ARMY_1', 15, 30)
    local leader = place('uel0105', 'ARMY_1', 10, 30)
    helper = place('uel0105', 'ARMY_1', 10, 27)
    WaitTicks(5)
    wreckish:SetHealth(wreckish, 1)
    leader:SetBuildRate(0.5)
    helper:SetBuildRate(0.5)
    IssueRepair({ leader }, wreckish)
    IssueGuard({ helper }, leader)
    until_true(50, function() return leader:IsUnitState('Repairing') end)
    tick = until_true(50, function() return helper:IsUnitState('Repairing') end)
    gate.row(tick, 'a repair is helped with')
    -- Called away, the first leaves the rest of it to the other.
    IssueClearCommands({ leader })
    WaitTicks(10)
    gate.row(helper:IsUnitState('Repairing') and not leader:IsUnitState('Repairing'), 'and the helper goes on without its leader')
    IssueClearCommands({ helper })
    local captive = place('ueb1101', 'ARMY_2', 13, 36)
    WaitTicks(5)
    IssueCapture({ leader }, captive)
    IssueGuard({ helper }, leader)
    until_true(50, function() return leader:IsUnitState('Capturing') end)
    tick = until_true(50, function() return helper:IsUnitState('Capturing') end)
    gate.row(tick, 'a capture is helped with')
    IssueClearCommands({ leader, helper })
    captive:Destroy()

    -- A building goes on without the one who began it.
    told = hears(helper)
    IssueBuildMobile({ leader }, spot(20, 45), 'ueb1101', {})
    IssueGuard({ helper }, leader)
    leader:SetBuildRate(5)
    helper:SetBuildRate(5)
    until_true(200, function() return helper:IsUnitState('Building') and leader:IsUnitState('Building') end)
    local plant = leader:GetFocusUnit()
    gate.row(state(helper) == 'Building ' and told[1] == 'MobileBuild' and helper:GetFocusUnit() == plant,
        'who helps with a building it knows is ' .. state(helper) .. 'and hears ' .. tostring(told[1]))
    local at = brain:NumCurrentlyBuilding(categories.ueb1101, categories.ENGINEER)
    gate.row(at == 2 and brain:IsAnyEngineerBuilding(categories.ueb1101), 'and both of them count: ' .. at)
    IssueClearCommands({ leader })
    IssueMove({ leader }, spot(40, 45))
    tick = until_true(400, function() return plant:GetFractionComplete() == 1 and not plant:IsBeingBuilt() end)
    WaitTicks(3)
    gate.row(tick and not helper:IsUnitState('Building'), 'a helper finishes the building alone: ' .. tostring(tick))

    -- One that it could not put up itself.
    local better = place('uel0208', 'ARMY_1', 25, 60)
    helper = place('uel0105', 'ARMY_1', 25, 56)
    WaitTicks(5)
    better:SetBuildRate(1)
    helper:SetBuildRate(1)
    told = hears(helper)
    IssueBuildMobile({ better }, spot(32, 60), 'ueb1201', {})
    IssueGuard({ helper }, better)
    until_true(200, function() return state(helper) ~= '' end)
    gate.row(state(better) == 'Building ' and state(helper) == 'Repairing ' and told[1] == 'Repair'
        and helper:GetFocusUnit() == better:GetFocusUnit(),
        'who helps with one it does not know is ' .. state(helper) .. 'and hears ' .. tostring(told[1]))
    IssueClearCommands({ better, helper })

    -- A unit on a pad. The helper may be the one that finishes it, and the factory goes on.
    local maker = place('ueb0101', 'ARMY_1', 52, 36)
    helper = place('uel0105', 'ARMY_1', 52, 43)
    WaitTicks(5)
    maker:SetBuildRate(0.5)
    helper:SetBuildRate(0.5)
    told = hears(helper)
    maker.OnPrepareArmToBuild = no_arm
    local rally = spot(62, 48)
    IssueClearFactoryCommands({ maker })
    IssueFactoryRallyPoint({ maker }, rally)
    IssueGuard({ helper }, maker)
    IssueBuildFactory({ maker }, 'uel0201', 2)
    until_true(200, function() return state(helper) ~= '' end)
    gate.row(state(maker) == 'Building ' and state(helper) == 'Repairing ' and told[1] == 'Repair',
        'who helps a factory is ' .. state(helper) .. 'and hears ' .. tostring(told[1]) .. ', the factory is ' .. state(maker))
    local first = maker.UnitBeingBuilt
    local shipped_end = first.OnStopBeingBuilt
    who = nil
    first.OnStopBeingBuilt = function(self, builder, layer)
        who = builder
        return shipped_end(self, builder, layer)
    end
    helper:SetBuildRate(2000)
    tick = until_true(600, function() return table.getn(maker:GetCommandQueue()) == 0 end)
    WaitTicks(5)
    local tanks, done = brain:GetListOfUnits(categories.uel0201, false), 0
    for _, tank in tanks do
        if not tank:IsBeingBuilt() and tank:GetFractionComplete() == 1 then done = done + 1 end
    end
    gate.row(tick and done == 2 and state(maker) == '' and state(helper) == '',
        done .. ' tanks after ' .. tostring(tick) .. ' ticks, and nobody is at work any more')
    local farthest
    until_true(400, function()
        farthest = 0
        for _, tank in tanks do
            local p = tank:GetPosition()
            farthest = math.max(farthest, VDist2(p[1], p[3], rally[1], rally[3]))
        end
        return farthest < 5
    end)
    gate.row(who == maker and done == 2 and farthest < 5, 'they are the factory\'s: its script hears of ' .. (who == maker and 'it'
        or who == helper and 'the helper' or 'nobody') .. ', and they go where it sends them, as near as ' .. farthest)
    gate.row(arms == 0, 'neither an upgrade nor a factory gets an arm ready: ' .. arms)

    -- A station helps another one with its upgrade. In FAF one that hears it is to BUILD what it can
    -- only become destroys it (Unit.lua, UpgradeOnlyCategory).
    local one, two = place('xrb0104', 'ARMY_1', 35, 30), place('xrb0104', 'ARMY_1', 41, 30)
    WaitTicks(5)
    IssueUpgrade({ one }, 'xrb0204')
    until_true(50, function() return one.UnitBeingBuilt end)
    local becomes = one.UnitBeingBuilt
    told = hears(two)
    IssueGuard({ two }, one)
    until_true(50, function() return state(two) ~= '' end)
    WaitTicks(5)
    local stood = becomes and not becomes:BeenDestroyed()
    local at_it = state(two)
    one:SetBuildRate(500)
    two:SetBuildRate(500)
    tick = stood and until_true(300, function() return becomes:BeenDestroyed() or not becomes:IsBeingBuilt() end)
    gate.row(stood and at_it == 'Repairing ' and tick and not becomes:BeenDestroyed() and becomes:GetFractionComplete() == 1,
        'a Hive that helps a Hive is ' .. at_it .. 'and hears ' .. tostring(told[1]) .. '; the new one '
        .. (stood and not becomes:BeenDestroyed() and 'is there' or 'is gone'))

    -- What repairs turns its arm to it, as what builds does, and before its script hears that it begins
    -- (exe 0x006004a5, 0x00600682): so the gun is off before the weapons get their turn.
    local lord, hurt = place('uel0001', 'ARMY_1', 5, 55), place('ueb1101', 'ARMY_1', 12, 55)
    WaitTicks(5)
    local said = {}
    for event, word in { OnPrepareArmToBuild = 'arm', OnStartBuild = 'begin', OnStopBuild = 'end' } do
        local name, shipped = word, lord[event]
        lord[event] = function(self, what, order)
            table.insert(said, name)
            return shipped(self, what, order)
        end
    end
    hurt:SetHealth(hurt, 1)
    IssueRepair({ lord }, hurt)
    until_true(50, function() return lord:IsUnitState('Repairing') end)
    WaitTicks(2)
    text = table.concat(said, ' ')
    gate.row(text == 'arm begin', 'the arm of a commander that repairs is got ready: ' .. text)
    -- And again for what comes next in the same tick: the end of the first has put it away.
    local after = place('ueb1101', 'ARMY_1', 12, 59)
    WaitTicks(2)
    after:SetHealth(after, 1)
    IssueRepair({ lord }, after)
    lord:SetBuildRate(100)
    tick = until_true(200, function() return lord:GetFocusUnit() == after end)
    WaitTicks(2)
    text = table.concat(said, ' ')
    gate.row(tick and text == 'arm begin end arm begin' and lord:IsUnitState('Repairing'),
        'and once more for the building after that: ' .. text)
    gate.done()
end)
