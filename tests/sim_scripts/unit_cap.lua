-- What the unit cap counts is the sum of General.CapCost, and every new unit asks whether its
-- own cost still goes under it (exe 0x0074fda0). A builder that hears no keeps its order and
-- asks again every 9 ticks. What a building is upgraded to does not ask, and takes the place of
-- the old one. A loaded transport is given with everybody aboard or not at all (that rule is
-- ours).
gate.want = 17
gate.ticks = 24000

local function site(size, wet)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    if wet then good = GetSurfaceHeight(x + dx, z + dz) - ground > 5
                    else good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5 end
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
    local x, z = site(40)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 45, z + 45)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    local commander = brain:GetListOfUnits(categories.COMMAND, false)[1]
    WaitTicks(60)
    IssueClearCommands({ commander })
    commander:SetProductionPerSecondEnergy(50000)
    commander:SetProductionPerSecondMass(5000)
    commander:SetProductionActive(true)

    local function make(id, dx, dz)
        return CreateUnitHPR(id, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function cost(unit) return unit:GetBlueprint().General.CapCost or 1 end
    local function same(a, b) return math.abs(a - b) < 0.01 end
    local hall, radar = make('ueb0101', 12, 12), make('ueb3101', 31, 11)
    for i = 0, 4 do make('ueb5101', 4.5 + i, 33.5) end
    WaitTicks(5)
    local units, sum = brain:GetListOfUnits(categories.ALLUNITS, false), 0
    for _, unit in units do sum = sum + cost(unit) end
    local total = GetArmyUnitCostTotal(1)
    gate.row(same(total, sum), table.getn(units) .. ' units cost ' .. total .. ' of the cap, by their blueprints ' .. sum)

    local heard = 0
    brain.OnUnitCapLimitReached = function() heard = heard + 1 end
    SetArmyUnitCap(1, math.ceil(total))
    WaitTicks(2)
    gate.row(same(brain:GetArmyStat('UnitCap_Current', 0).Value, total)
        and brain:GetArmyStat('UnitCap_MaxCap', 0).Value == GetArmyUnitCap(1), 'the statistics say the same')

    IssueBuildFactory({ hall }, 'uel0105', 1)
    WaitTicks(40)
    gate.row(not hall.UnitBeingBuilt and table.getn(hall:GetCommandQueue()) == 1,
        'with room for ' .. GetArmyUnitCap(1) - total .. ' a factory does not begin a unit, and keeps the order')
    gate.row(heard >= 2 and heard <= 5, 'its brain hears so each time it asks: ' .. heard .. ' times in 40 ticks')
    heard = 0
    gate.row(not pcall(make, 'uel0105', 35, 35) and heard == 1, 'a script cannot make one either')

    IssueUpgrade({ radar }, 'ueb3201')
    WaitTicks(20)
    local next = radar.UnitBeingBuilt
    gate.row(next and radar:IsUnitState('NoCost') and next:IsUnitState('BeingUpgraded')
        and same(GetArmyUnitCostTotal(1), total - cost(radar) + cost(next)),
        'but a radar is upgraded, and the new one counts for the old: ' .. GetArmyUnitCostTotal(1))
    local after = next and total - cost(radar) + cost(next)
    for _ = 1, 4000 do
        if not next or next:GetFractionComplete() == 1 then break end
        WaitTicks(1)
    end
    WaitTicks(10)
    gate.row(next and radar:BeenDestroyed() and not next:IsUnitState('BeingUpgraded')
        and same(GetArmyUnitCostTotal(1), after), 'and when it is done: ' .. GetArmyUnitCostTotal(1))

    gate.row(not hall.UnitBeingBuilt, 'the factory still waits')
    SetArmyUnitCap(1, GetArmyUnitCap(1) + 1)
    WaitTicks(12)
    gate.row(hall.UnitBeingBuilt and hall:IsUnitState('Building'), 'and begins when there is room')

    -- A gift to an army whose cap has room for `spare` more than it takes.
    SetArmyUnitCap(1, 1000)
    SetAlliance(1, 2, 'Ally') SetAlliance(2, 1, 'Ally')
    local ally, told = ArmyBrains[2], 0
    ally.OnFailedUnitTransfer = function() told = told + 1 end
    local function within(ticks, test)
        for tick = 0, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function give(transport, crew, spare)
        local all = GetArmyUnitCostTotal(2) + cost(transport)
        for _, unit in crew do all = all + cost(unit) end
        SetArmyUnitCap(2, math.ceil(all) + spare)
        local gift = ChangeUnitArmy(transport, 2)
        SetArmyUnitCap(2, 1000)
        return gift
    end
    local function aboard(transport, crew)
        local n = 0
        for _, unit in crew do
            if not unit:IsDead() and unit:IsUnitState('Attached') then n = n + 1 end
        end
        return n == table.getn(crew) and table.getn(transport:GetCargo()) == n
    end
    local function high(unit)
        local at = unit:GetPosition()
        return at[2] - GetSurfaceHeight(at[1], at[3]) > 5
    end
    local wx, wz = site(40, true)

    local bus, crew = make('uea0107', 30, 25), { make('uel0201', 26, 32), make('uel0307', 34, 32) }
    WaitTicks(60)
    gate.row(crew[2]:ShieldIsOn(), 'a mobile shield is on')
    IssueTransportLoad(crew, bus)
    within(1500, function() return aboard(bus, crew) end)
    IssueMove({ bus }, { x + 10, 0, z + 5 })
    within(100, function() return high(bus) end)
    local gift = give(bus, crew, -1)
    WaitTicks(60)
    gate.row(not gift and told == 1 and bus:GetArmy() == 1 and aboard(bus, crew),
        'with room for all but one an ally gets nothing, and everybody stays aboard')
    IssueMove({ bus }, { wx + 20, 0, wz + 20 })
    within(3000, function()
        local at = bus:GetPosition()
        return VDist2(at[1], at[3], wx + 20, wz + 20) < 5
    end)
    gift = give(bus, crew, -1)
    WaitTicks(100)
    gate.row(not gift and told == 2 and aboard(bus, crew), 'nor does anybody drown over water')
    IssueTransportUnload({ bus }, { x + 20, 0, z + 20 })
    within(3000, function() return not crew[1]:IsUnitState('Attached') and not crew[2]:IsUnitState('Attached') end)
    local on = within(400, function() return crew[2]:ShieldIsOn() and crew[2]:GetCurrentLayer() == 'Land' end)
    gate.row(on, 'set down, it stands there with its shield on after ' .. tostring(on) .. ' ticks')

    IssueTransportLoad(crew, bus)
    within(1500, function() return aboard(bus, crew) end)
    gift = give(bus, crew, 0)
    WaitTicks(20)
    gate.row(gift and gift:GetArmy() == 2 and table.getn(gift:GetCargo()) == 2 and gift:GetCargo()[1]:GetArmy() == 2
        and bus:BeenDestroyed() and crew[1]:BeenDestroyed(), 'with room for all of them the ally gets them all, still aboard')
    if gift then gift:Destroy() end

    local function float(id, dx, dz)
        return CreateUnitHPR(id, 'ARMY_1', wx + dx, GetSurfaceHeight(wx + dx, wz + dz), wz + dz, 0, 0, 0)
    end
    local carrier, planes = float('uas0303', 20, 20), { float('uaa0102', 17, 8), float('uaa0102', 23, 8) }
    WaitTicks(3)
    for _, plane in planes do carrier:AddUnitToStorage(plane) end
    WaitTicks(5)
    local function stored(plane) return plane:IsUnitState('Attached') and not plane.CanTakeDamage end
    gift = give(carrier, planes, -1)
    WaitTicks(20)
    gate.row(not gift and aboard(carrier, planes) and stored(planes[1]) and stored(planes[2]),
        'a carrier that is refused has its two in the hold')
    gift = give(carrier, planes, 0)
    WaitTicks(20)
    local got = gift and gift:GetCargo() or {}
    gate.row(table.getn(got) == 2 and got[1]:GetArmy() == 2 and stored(got[1]) and stored(got[2]),
        'one that is taken has ' .. table.getn(got) .. ' in its hold')
    IssueTransportUnload({ gift }, { wx + 20, 0, wz + 32 })
    local out = within(600, function() return not got[1]:IsUnitState('Attached') and not got[2]:IsUnitState('Attached') end)
    gate.row(out and got[1].CanTakeDamage and got[1]:GetCurrentLayer() == 'Air', 'and sends them out: ' .. tostring(out) .. ' ticks')
    gate.done()
end)
