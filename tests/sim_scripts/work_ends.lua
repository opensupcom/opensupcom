-- What a unit is doing ends when its order ends, whoever takes the order away, and the scripts
-- hear what the destructor of that task tells them. One record says what it is doing, so every
-- kind of work is asked the same here.
gate.want = 21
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
    local function rich()
        brain:GiveStorage('Mass', 100000)
        brain:GiveStorage('Energy', 1000000)
        brain:GiveResource('Mass', 100000)
        brain:GiveResource('Energy', 1000000)
    end
    rich()
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    -- What the scripts hear, in the order they hear it.
    local heard = {}
    local function listen(unit, who, names)
        for _, name in names do
            local key, shipped = name, unit[name]
            unit[key] = function(self, a, b, c)
                table.insert(heard, who .. ' ' .. key)
                return shipped(self, a, b, c)
            end
        end
    end
    local function said() local text = table.concat(heard, ', ') heard = {} return text end
    local function until_true(ticks, test)
        for _ = 1, ticks do
            if test() then return true end
            WaitTicks(1)
        end
        return test()
    end
    local function away(unit)
        IssueClearCommands({ unit })
        IssueMove({ unit }, spot(65, 65))
    end

    -- A capture. The captive is let go, the energy is, and it can be begun again.
    local captor = place('uel0105', 'ARMY_1', 5, 5)
    local captive = place('ueb2101', 'ARMY_2', 9, 5)
    listen(captor, 'captor', { 'OnStopCapture', 'OnFailedCapture' })
    listen(captive, 'captive', { 'OnStopBeingCaptured', 'OnFailedBeingCaptured' })
    WaitTicks(5)
    local function capturing()
        return captor:IsUnitState('Capturing') and captive:IsUnitState('BeingCaptured')
    end
    local before = brain:GetEconomyRequested('ENERGY')
    IssueCapture({ captor }, captive)
    local ran = until_true(50, capturing)
    WaitTicks(5)
    local during = brain:GetEconomyRequested('ENERGY')
    said()
    away(captor)
    WaitTicks(3)
    local text = said()
    gate.row(ran and not captor:IsUnitState('Capturing') and not captive:IsUnitState('BeingCaptured'),
        'a captor that is sent away lets go (it had begun: ' .. tostring(ran) .. ')')
    gate.row(text == 'captive OnFailedBeingCaptured, captor OnFailedCapture', 'they hear: ' .. text)
    gate.row(during > before and math.abs(brain:GetEconomyRequested('ENERGY') - before) < 0.001,
        'it asked for ' .. during .. ' energy and asks for ' .. brain:GetEconomyRequested('ENERGY') .. ' again, before ' .. before)

    IssueClearCommands({ captor })
    IssueCapture({ captor }, captive)
    ran = until_true(400, capturing)
    captor:Kill()
    gate.row(ran and not captive:IsUnitState('BeingCaptured'), 'a captor that is killed lets go at once')
    WaitTicks(5)
    said()

    -- What it captures is destroyed under its hands.
    captor = place('uel0105', 'ARMY_1', 5, 5)
    listen(captor, 'captor', { 'OnStopCapture', 'OnFailedCapture' })
    WaitTicks(3)
    IssueCapture({ captor }, captive)
    ran = until_true(50, capturing)
    captive:Destroy()
    WaitTicks(3)
    text = said()
    gate.row(ran and text == 'captor OnStopCapture' and not captor:IsUnitState('Capturing'),
        'the captive is destroyed: ' .. text)
    captor:Destroy()

    -- An upgrade of the commander.
    local acu = place('uel0001', 'ARMY_1', 5, 15)
    listen(acu, 'acu', { 'OnWorkFail' })
    WaitTicks(5)
    local function enhance(name) IssueScript({ acu }, { TaskName = 'EnhanceTask', Enhancement = name }) end
    enhance('AdvancedEngineering')
    ran = until_true(20, function() return acu:IsUnitState('Enhancing') and acu:GetWorkProgress() > 0 end)
    away(acu)
    WaitTicks(3)
    text = said()
    gate.row(ran and text == 'acu OnWorkFail' and not acu:IsUnitState('Enhancing') and not acu:IsUnitState('Upgrading')
        and acu:GetWorkProgress() == 0, 'a commander sent away stops its upgrade: ' .. text)
    gate.row(acu:GetConsumptionPerSecondEnergy() == 0, 'and draws ' .. acu:GetConsumptionPerSecondEnergy() .. ' energy')
    IssueClearCommands({ acu })
    acu:SetBuildRate(3000)
    enhance('HeavyAntiMatterCannon')
    until_true(200, function() return acu:HasEnhancement('HeavyAntiMatterCannon') end)
    gate.row(acu:HasEnhancement('HeavyAntiMatterCannon') and not acu:HasEnhancement('AdvancedEngineering'),
        'the next one it is ordered is the one it gets')
    acu:Destroy()

    -- The upgrade of a building: what it was becoming goes with the order.
    local hall = place('ueb0101', 'ARMY_1', 30, 10)
    listen(hall, 'hall', { 'OnFailedToBuild', 'OnStopBuild' })
    WaitTicks(5)
    IssueUpgrade({ hall }, 'ueb0201')
    ran = until_true(50, function() return hall.UnitBeingBuilt and hall.UnitBeingBuilt:GetFractionComplete() > 0 end)
    local next_hall = hall.UnitBeingBuilt
    WaitTicks(5)
    said()
    IssueClearCommands({ hall })
    text = said()
    gate.row(ran and text == 'hall OnFailedToBuild, hall OnStopBuild', 'a cancelled upgrade: ' .. text)
    WaitTicks(3)
    gate.row(next_hall:BeenDestroyed() and not hall:BeenDestroyed() and not hall:IsUnitState('Building'),
        'the half-built factory is gone and the old one stands')

    -- A factory's product, cancelled half-way.
    IssueBuildFactory({ hall }, 'uel0105', 1)
    ran = until_true(50, function() return hall.UnitBeingBuilt ~= next_hall and hall.UnitBeingBuilt:GetFractionComplete() > 0.05 end)
    local product = hall.UnitBeingBuilt
    said()
    IssueClearCommands({ hall })
    text = said()
    WaitTicks(5)
    gate.row(ran and product:BeenDestroyed() and text == 'hall OnFailedToBuild, hall OnStopBuild',
        'a cancelled product is gone: ' .. text)

    -- An engineer's building stays, for somebody to go on with; and a helper
    -- that leaves has no say in what becomes of it.
    local builder = place('uel0105', 'ARMY_1', 5, 35)
    local helper = place('uel0105', 'ARMY_1', 5, 38)
    listen(builder, 'builder', { 'OnFailedToBuild', 'OnStopBuild' })
    listen(helper, 'helper', { 'OnFailedToBuild', 'OnStopBuild' })
    WaitTicks(5)
    IssueBuildMobile({ builder }, spot(12, 36), 'ueb0101', {})
    IssueGuard({ helper }, builder)
    ran = until_true(200, function()
        return builder.UnitBeingBuilt and helper:IsUnitState('Building')
            and builder.UnitBeingBuilt:GetFractionComplete() > 0.05
    end)
    local building = builder.UnitBeingBuilt
    listen(building, 'building', { 'OnFailedToBeBuilt' })
    said()
    away(helper)
    text = said()
    WaitTicks(5)
    local at = building:GetFractionComplete()
    WaitTicks(5)
    gate.row(ran and text == 'helper OnStopBuild' and not building:BeenDestroyed() and not helper:IsUnitState('Building'),
        'a helper that leaves: ' .. text)
    gate.row(not building:BeenDestroyed() and building:GetFractionComplete() > at, 'the builder goes on')
    said()
    away(builder)
    text = said()
    WaitTicks(5)
    gate.row(text == 'builder OnStopBuild, builder OnFailedToBuild' and not building:BeenDestroyed(),
        'an engineer that leaves: ' .. text .. ', and the building stays')

    -- What an engineer builds is destroyed under its hands.
    building:Destroy()
    IssueClearCommands({ builder })
    WaitTicks(2)
    IssueBuildMobile({ builder }, spot(12, 36), 'ueb0101', {})
    ran = until_true(300, function() return builder.UnitBeingBuilt and not builder.UnitBeingBuilt:BeenDestroyed() end)
    building = builder.UnitBeingBuilt
    said()
    building:Destroy()
    WaitTicks(1) -- when the tick is over it is gone, and nobody builds it any more
    text = said()
    gate.row(ran and text == 'builder OnStopBuild, builder OnFailedToBuild' and not builder:IsUnitState('Building'),
        'the building is destroyed: ' .. text)

    -- An engineer that is still on its way has failed as well, once.
    IssueBuildMobile({ builder }, spot(60, 40), 'ueb0101', {})
    WaitTicks(3)
    said()
    IssueClearCommands({ builder })
    text = said()
    gate.row(text == 'builder OnFailedToBuild', 'an engineer on its way: ' .. text)

    -- Teleport and a task of the scripts' own end the same way.
    local jumper = place('ual0001', 'ARMY_1', 5, 50)
    listen(jumper, 'jumper', { 'OnTeleportUnit', 'OnFailedTeleport' })
    WaitTicks(3)
    jumper:AddCommandCap('RULEUCC_Teleport') -- its enhancement does this
    IssueTeleport({ jumper }, spot(50, 50))
    ran = until_true(5, function() return jumper:IsUnitState('Teleporting') end)
    said()
    IssueClearCommands({ jumper })
    text = said()
    gate.row(ran and text == 'jumper OnFailedTeleport' and not jumper:IsUnitState('Teleporting'), 'a teleport: ' .. text)

    -- Loading and unloading are states of an order too.
    local tank = place('uel0201', 'ARMY_1', 40, 60)
    local plane = place('uea0107', 'ARMY_1', 5, 60)
    WaitTicks(3)
    IssueTransportLoad({ tank }, plane)
    ran = until_true(300, function() return tank:IsUnitState('TransportLoading') end)
    IssueClearCommands({ tank })
    WaitTicks(2)
    gate.row(ran and not tank:IsUnitState('TransportLoading'), 'a tank that is told not to load')
    IssueTransportLoad({ tank }, plane)
    ran = until_true(600, function() return tank:IsUnitState('Attached') end)
    gate.row(ran and not tank:IsUnitState('TransportLoading'), 'nor is one loading that has been loaded')
    IssueTransportUnload({ plane }, spot(5, 5))
    ran = until_true(300, function() return plane:IsUnitState('TransportUnloading') end)
    IssueClearCommands({ plane })
    WaitTicks(2)
    gate.row(ran and not plane:IsUnitState('TransportUnloading'), 'a transport that is told not to unload')

    -- An order given again is a new one, and the unit is at work once.
    IssueClearCommands({ builder })
    IssueRepair({ builder }, hall)
    hall:SetHealth(hall, 10)
    said()
    ran = until_true(300, function() return builder:IsUnitState('Repairing') end)
    said()
    IssueClearCommands({ builder })
    text = said()
    gate.row(ran and text == 'builder OnStopBuild' and not builder:IsUnitState('Repairing'), 'a repair: ' .. text)
    gate.done()
end)
