-- What a script orders goes behind what the unit has to do already. A script that wants an
-- empty queue empties it itself. FAF's engineer script repairs, reclaims and then builds with
-- three calls in one tick.
gate.want = 26
gate.ticks = 3000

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
    local x, z = site(60)
    WaitTicks(60)
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function length(unit) return table.getn(unit:GetCommandQueue()) end

    local worker = place('uel0105', 'ARMY_1', 10.5, 10.5)
    local tank = place('uel0201', 'ARMY_1', 10.5, 15.5)
    local friend = place('uel0201', 'ARMY_1', 40.5, 10.5)
    friend:SetHealth(nil, friend:GetMaxHealth() * 0.5)
    local foe = place('ueb1101', 'ARMY_2', 50, 50)
    foe:SetCanTakeDamage(false)
    local commander = place('uel0001', 'ARMY_1', 10.5, 25.5)
    local healer = place('ual0105', 'ARMY_1', 10.5, 30.5)
    local plane = place('uea0107', 'ARMY_1', 20.5, 40.5)
    commander:AddCommandCap('RULEUCC_Teleport') -- as its upgrade does
    local launcher = place('ueb2108', 'ARMY_1', 20, 50)
    local silo = place('ueb2305', 'ARMY_1', 34, 50)
    launcher:SetAutoMode(false) -- or each has begun a missile of itself
    silo:SetAutoMode(false)
    local hall = place('ueb0101', 'ARMY_1', 30.5, 30.5)
    local rock
    for _, prop in GetReclaimablesInRect(Rect(0, 0, 1024, 1024)) do
        if IsProp(prop) and prop.MaxMassReclaim and prop.MaxMassReclaim > 0 then
            rock = CreatePropHPR(prop:GetBlueprint().BlueprintId, x + 45, GetSurfaceHeight(x + 45, z + 20), z + 20, 0, 0, 0)
            rock.MaxMassReclaim, rock.MaxEnergyReclaim, rock.TimeReclaim = 400, 0, 10 -- FAF's names
            rock.MassReclaim, rock.EnergyReclaim, rock.ReclaimTimeMassMult = 400, 0, 10 -- and vanilla's
            break
        end
    end
    WaitTicks(5)

    -- The unit has something to do; the script orders something else.
    local function behind(name, unit, issue, first)
        IssueClearCommands({ unit })
        if first then first() else IssueMove({ unit }, spot(55, 5)) end
        local before = length(unit)
        issue()
        gate.row(before == 1 and length(unit) == 2, name .. ' goes behind: ' .. before .. ' -> ' .. length(unit))
        IssueClearCommands({ unit })
    end
    behind('IssueRepair', worker, function() IssueRepair({ worker }, friend) end)
    behind('IssueReclaim', worker, function() IssueReclaim({ worker }, rock) end)
    behind('IssueCapture', worker, function() IssueCapture({ worker }, foe) end)
    behind('IssueGuard', worker, function() IssueGuard({ worker }, friend) end)
    behind('IssueBuildMobile', worker, function() IssueBuildMobile({ worker }, spot(20, 8), 'ueb1101', {}) end)
    behind('IssueAttack', tank, function() IssueAttack({ tank }, foe) end)
    behind('IssueAggressiveMove', tank, function() IssueAggressiveMove({ tank }, spot(50, 10)) end)
    behind('IssueMoveOffFactory', tank, function() IssueMoveOffFactory({ tank }, spot(50, 10)) end)
    behind('IssueOverCharge', commander, function() IssueOverCharge({ commander }, foe) end)
    behind('IssueTeleport', commander, function() IssueTeleport({ commander }, spot(50, 5)) end)
    behind('IssueSacrifice', healer, function() IssueSacrifice({ healer }, friend) end)
    behind('IssueTransportLoad', tank, function() IssueTransportLoad({ tank }, plane) end)
    behind('IssueTransportUnload', plane, function() IssueTransportUnload({ plane }, spot(50, 40)) end)
    behind('IssueUpgrade', hall, function() IssueUpgrade({ hall }, 'ueb0201') end,
        function() IssueBuildFactory({ hall }, 'uel0105', 1) end)
    behind('IssueTactical', launcher, function() IssueTactical({ launcher }, spot(50, 50)) end,
        function() IssueTactical({ launcher }, spot(45, 50)) end)
    behind('IssueNuke', silo, function() IssueNuke({ silo }, spot(50, 50)) end,
        function() IssueNuke({ silo }, spot(45, 50)) end)
    behind('IssueStop', tank, function() IssueStop({ tank }) end)
    -- A missile to build is no order: the silo is asked, the queue stays.
    IssueTactical({ launcher }, spot(45, 50))
    IssueSiloBuildTactical({ launcher })
    gate.row(length(launcher) == 1 and gate.shown(launcher):GetMissileInfo().tacticalSiloBuildCount == 1,
        'IssueSiloBuildTactical asks the silo and leaves the queue alone: ' .. length(launcher))
    IssueClearCommands({ launcher })

    -- A platoon's orders too.
    local brain = ArmyBrains[1]
    local function squad(unit)
        local platoon = brain:MakePlatoon('', '')
        brain:AssignUnitsToPlatoon(platoon, { unit }, 'Attack', 'None')
        return platoon
    end
    behind('platoon:AttackTarget', tank, function() squad(tank):AttackTarget(foe) end)
    behind('platoon:MoveToLocation', tank, function() squad(tank):MoveToLocation(spot(50, 10), false) end)
    behind('platoon:AggressiveMoveToLocation', tank, function() squad(tank):AggressiveMoveToLocation(spot(50, 10)) end)
    behind('platoon:GuardTarget', tank, function() squad(tank):GuardTarget(friend) end)
    local cargo = place('uel0201', 'ARMY_1', 22.5, 44.5)
    WaitTicks(3)
    IssueTransportLoad({ cargo }, plane)
    for _ = 1, 400 do
        if cargo:IsUnitState('Attached') then break end
        WaitTicks(1)
    end
    WaitTicks(5)
    behind('platoon:UnloadAllAtLocation', plane, function() squad(plane):UnloadAllAtLocation(spot(50, 40)) end)

    -- They are carried out in that order.
    IssueMove({ worker }, spot(16, 12))
    IssueRepair({ worker }, friend)
    local there, mended
    for _ = 1, 400 do
        local p = worker:GetPosition()
        there = there or VDist2(p[1], p[3], x + 16, z + 12) < 1.5
        if worker:IsUnitState('Repairing') then mended = there break end
        WaitTicks(1)
    end
    gate.row(mended, 'the move first, then the repair')

    -- An emptied queue is empty, and a queue has an end.
    IssueMove({ worker }, spot(20, 12))
    IssueClearCommands({ worker })
    gate.row(length(worker) == 0, 'IssueClearCommands empties it')
    for _ = 1, 600 do IssueMove({ tank }, spot(50, 10)) end
    gate.row(length(tank) == 501, 'a queue of more than 500 takes no more: ' .. length(tank))
    gate.done()
end)
