-- The orders round transports: a ferry with its beacon, fetching, helping along, letting some
-- get off, docking, and a platoon's.
gate.want = 22
gate.ticks = 9000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 2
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
    local x, z = site(100)
    WaitTicks(20)
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function place(bp, dx, dz)
        local p = spot(dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', p[1], p[2], p[3], 0, 0, 0)
    end
    local function within(ticks, test)
        for tick = 1, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function away(unit, p)
        local q = unit:GetPosition()
        return VDist2(q[1], q[3], p[1], p[3])
    end
    local function aboard(unit) return unit:IsUnitState('Attached') end
    local function on_ground(unit) return not aboard(unit) and unit:GetCurrentLayer() == 'Land' end
    local function all(units, test)
        for _, u in units do if not test(u) then return false end end
        return true
    end
    local function beacons()
        return ArmyBrains[1]:GetListOfUnits(categories.FERRYBEACON, false, false) or {}
    end

    -- A ferry: from one point over a second to a third, with what waits at its beacon.
    local ferry = place('uea0107', 8, 8)
    local points = { spot(12, 20), spot(40, 60), spot(80, 20) }
    for _, p in points do IssueFerry({ ferry }, p) end
    local marked = within(100, function() return table.getn(beacons()) == 1 end)
    local beacon = beacons()[1]
    gate.row(marked and away(beacon, points[1]) < 1 and beacon:GetAIBrain() == ArmyBrains[1],
        'a beacon marks the first point of the route: ' .. tostring(beacon and beacon.UnitId))
    gate.row(ferry:IsUnitState('Ferrying'), 'the transport is ferrying')
    local first, second = {}, {}
    for i = 1, 6 do first[i] = place('uel0201', 20 + i * 2, 8) end
    for i = 1, 3 do second[i] = place('uel0201', 20 + i * 2, 12) end
    WaitTicks(3)
    IssueTransportLoad(first, beacon)
    IssueMove(first, spot(80, 40))
    WaitTicks(2)
    gate.row(first[1]:IsUnitState('WaitForFerry'), 'a tank sent to the beacon waits for the ferry')
    local up = within(1200, function() return all(first, aboard) end)
    gate.row(up, 'the ferry takes the six along after ' .. tostring(up) .. ' ticks')
    IssueTransportLoad(second, beacon)
    local over_middle = 1e9
    local down = within(1500, function()
        over_middle = math.min(over_middle, away(ferry, points[2]))
        return all(first, on_ground)
    end)
    gate.row(down and over_middle < 12, string.format('it goes over the middle point, %.1f from it', over_middle))
    local worst = 0
    for _, u in first do worst = math.max(worst, away(u, points[3])) end
    gate.row(down and worst < 14, string.format('and lets them go at the last after %s ticks: at most %.1f away', tostring(down), worst))
    local went = within(600, function() return all(first, function(u) return away(u, spot(80, 40)) < 8 end) end)
    gate.row(went, 'there they carry out what they were told next')
    local again = within(3000, function() return all(second, on_ground) and away(second[1], points[3]) < 14 end)
    gate.row(again, 'it comes back for those who came later: ' .. tostring(again) .. ' ticks')
    IssueClearCommands({ ferry })
    WaitTicks(5)
    gate.row(table.getn(beacons()) == 0 and not ferry:IsUnitState('Ferrying'), 'the beacon goes with the order')

    -- Fetch that one: the nearest of two transports does.
    local far, near = place('uea0107', 90, 90), place('uea0107', 50, 50)
    local lost = place('uel0201', 60, 40)
    WaitTicks(3)
    gate.order({ far, near }, 'TransportReverseLoadUnits', 0, 0, lost)
    WaitTicks(2)
    gate.row(table.getn(near:GetCommandQueue()) == 1 and table.getn(far:GetCommandQueue()) == 0,
        'of two transports the nearer is to fetch it')
    local fetched = within(900, function() return aboard(lost) end)
    gate.row(fetched and table.getn(near:GetCargo()) == 1, 'it fetches it after ' .. tostring(fetched) .. ' ticks')

    -- Let one kind get off.
    local worker = place('uel0105', 56, 44)
    IssueTransportLoad({ worker }, near)
    within(900, function() return aboard(worker) end)
    IssueTransportUnloadSpecific({ near }, categories.ENGINEER, spot(50, 80))
    local off = within(900, function() return on_ground(worker) end)
    WaitTicks(30)
    gate.row(off and aboard(lost) and away(worker, spot(50, 80)) < 8, 'the engineer gets off, the tank stays: ' .. tostring(off) .. ' ticks')
    IssueTransportUnload({ near }, spot(50, 80))
    within(900, function() return on_ground(lost) end)

    -- Transports and ground units sent to one place.
    IssueClearCommands({ near, lost, worker })
    local plane, walker, close = place('uea0107', 10, 84), place('uel0106', 14, 90), place('uel0201', 88, 88)
    WaitTicks(60)
    gate.order({ plane, walker, close }, 'AssistMove', x + 92, z + 92)
    local rode, rode_too = false, false
    local there = within(2500, function()
        rode, rode_too = rode or aboard(walker), rode_too or aboard(close)
        return on_ground(walker) and away(walker, spot(92, 92)) < 10 and away(plane, spot(92, 92)) < 12
    end)
    gate.row(rode and not rode_too, 'one with far to walk is taken along, one that is nearly there is not')
    gate.row(there, 'they all come there: ' .. tostring(there) .. ' ticks')
    gate.row(within(300, function() return table.getn(plane:GetCommandQueue()) == 0 and table.getn(walker:GetCommandQueue()) == 0 end)
        and not plane:IsUnitState('AssistMoving'), 'and have done with the order')

    -- Docking.
    local pad = place('ueb5202', 60, 70)
    local scout = place('uea0101', 40, 90)
    WaitTicks(5)
    scout:SetFuelRatio(0.5)
    scout:SetHealth(scout, scout:GetMaxHealth() / 2)
    gate.order({ scout }, 'Dock', 0, 0, pad)
    local docked = within(900, function() return aboard(scout) end)
    gate.row(docked and scout:IsUnitState('Refueling'), 'an aircraft told to dock is on the pad after ' .. tostring(docked) .. ' ticks')
    local whole = within(3000, function() return not aboard(scout) and table.getn(scout:GetCommandQueue()) == 0 end)
    gate.row(whole and scout:GetFuelRatio() > 0.9 and scout:GetHealth() == scout:GetMaxHealth(),
        'and leaves it whole and full: ' .. tostring(whole) .. ' ticks')

    -- An order that is replaced leaves nothing behind.
    local bus, rider = place('uea0107', 20, 50), place('uel0201', 26, 60)
    WaitTicks(3)
    IssueTransportLoad({ rider }, bus)
    within(300, function() return rider:IsUnitState('TransportLoading') and bus:IsUnitState('TransportLoading') end)
    IssueClearCommands({ bus, rider })
    WaitTicks(12)
    gate.row(not rider:IsUnitState('TransportLoading') and not rider:IsUnitState('WaitingForTransport') and not bus:IsUnitState('TransportLoading'),
        'loading that is called off leaves neither of them loading')
    -- Whoever drops the order is not waited for.
    local other = place('uel0201', 30, 60)
    WaitTicks(3)
    IssueTransportLoad({ rider, other }, bus)
    IssueClearCommands({ other })
    local alone = within(900, function() return aboard(rider) end)
    gate.row(alone and not aboard(other) and within(60, function() return bus:IsIdleState() end),
        'one of two that is told otherwise is not waited for: ' .. tostring(alone) .. ' ticks')
    IssueTransportUnload({ bus }, spot(80, 80))
    WaitTicks(5)
    local unloading = bus:IsUnitState('TransportUnloading')
    IssueClearCommands({ bus })
    WaitTicks(3)
    gate.row(unloading and not bus:IsUnitState('TransportUnloading') and aboard(rider), 'nor does unloading, and the tank stays aboard')

    -- A platoon's.
    local brain = ArmyBrains[1]
    local platoon = brain:MakePlatoon('', '')
    local guard = place('uel0201', 20, 70)
    brain:AssignUnitsToPlatoon(platoon, { guard }, 'Attack', 'None')
    brain:AssignUnitsToPlatoon(platoon, { bus }, 'Scout', 'None')
    local ok = pcall(platoon.MoveToLocation, platoon, spot(30, 80), true, 'Attack')
    WaitTicks(2)
    gate.row(ok and table.getn(guard:GetCommandQueue()) == 1 and table.getn(bus:GetCommandQueue()) == 1,
        'a platoon sent off with its transports sends both')
    -- The shipped way the AI has units carried.
    IssueClearCommands({ bus, guard })
    IssueTransportUnload({ bus }, bus:GetPosition())
    within(600, function() return on_ground(rider) end)
    local goal = spot(84, 60)
    local done, result = false, nil
    ForkThread(function()
        result = import('/lua/ai/aiutilities.lua').UseTransports({ guard, rider }, { bus }, goal, platoon)
        done = true
    end)
    local carried = false
    local took = within(2500, function()
        carried = carried or (aboard(guard) and aboard(rider))
        return done
    end)
    gate.row(took and carried and away(guard, goal) < 12 and away(rider, goal) < 12,
        string.format('UseTransports carries two there in %s ticks: %.1f and %.1f away', tostring(took), away(guard, goal), away(rider, goal)))
    gate.done()
end)
