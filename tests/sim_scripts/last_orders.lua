-- Four orders that no script of the games gave before FAF 3841 had a function for each: to die, to be gone, to
-- pause, and to unload at a unit. Each waits until those before it are done.
gate.want = 14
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
    local x, z = site(80)
    WaitTicks(20)
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function place(bp, dx, dz)
        local p = spot(dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', p[1], p[2], p[3], 0, 0, 0)
    end
    local function away(p, dx, dz) return VDist2(p[1], p[3], x + dx, z + dz) end
    local function within(ticks, test)
        for tick = 1, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function wreck_near(dx, dz)
        for _, thing in GetReclaimablesInRect(Rect(x + dx - 4, z + dz - 4, x + dx + 4, z + dz + 4)) or {} do
            if IsProp(thing) and (thing.IsWreckage or thing.AssociatedBP) then return true end
        end
        return false
    end

    -- Two tanks with the same way: at its end one dies and the other is gone.
    local killed, gone = place('uel0201', 6, 6), place('uel0201', 6, 40)
    local by, kind, over, died, end_of_killed, end_of_gone
    local on_killed, on_destroy = killed.OnKilled, gone.OnDestroy
    killed.OnKilled = function(self, instigator, type, overkill)
        by, kind, over, end_of_killed = instigator, type, overkill, self:GetPosition()
        return on_killed(self, instigator, type, overkill)
    end
    gone.OnKilled = function() died = true end
    gone.OnDestroy = function(self)
        end_of_gone = self:GetPosition()
        return on_destroy(self)
    end
    IssueMove({ killed }, spot(26, 6))
    IssueKillSelf({ killed })
    IssueMove({ gone }, spot(26, 40))
    IssueDestroySelf({ gone })
    gate.row(not killed.Dead and table.getn(killed:GetCommandQueue()) == 2, 'to die is an order like others and waits')
    gate.row(not IsDestroyed(gone) and table.getn(gone:GetCommandQueue()) == 2, 'to be gone too')
    within(600, function() return end_of_killed and end_of_gone end)
    gate.row(end_of_killed and away(end_of_killed, 26, 6) < 2, 'the one dies where the way ends')
    gate.row(by == killed and kind == '' and over == 0, 'by its own hand: ' .. repr(kind) .. ', ' .. repr(over))
    gate.row(end_of_gone and away(end_of_gone, 26, 40) < 2 and not died, 'the other is gone there, and has not died')
    WaitTicks(60)
    gate.row(wreck_near(26, 6), 'who dies leaves a wreck')
    gate.row(not wreck_near(26, 40), 'who is gone leaves none')

    -- A pause is taken and given back at its turn.
    local worker = place('uel0105', 50, 6)
    IssueMove({ worker }, spot(62, 6))
    IssuePause({ worker })
    IssueMove({ worker }, spot(62, 18))
    gate.row(not worker:IsPaused(), 'a pause waits for its turn')
    within(300, function() return worker:IsPaused() end)
    gate.row(worker:IsPaused() and away(worker:GetPosition(), 62, 6) < 2, 'and comes where the first way ends')
    IssueClearCommands({ worker })
    IssuePause({ worker })
    WaitTicks(5)
    gate.row(not worker:IsPaused(), 'the next one ends it')

    -- A transport unloads at a unit, wherever that is by then; whoever carries nobody has no such order.
    local plane, tank = place('uea0107', 50, 30), place('uel0201', 54, 34)
    local beacon = place('uel0105', 40, 70)
    WaitTicks(3)
    IssueTransportLoad({ tank }, plane)
    within(600, function() return tank:IsUnitState('Attached') end)
    gate.row(tank:IsUnitState('Attached'), 'the tank is aboard')
    IssueTeleportToBeacon({ plane, worker }, beacon)
    gate.row(table.getn(worker:GetCommandQueue()) == 0, 'who is no transport is not asked to unload')
    Warp(beacon, Vector(unpack(spot(20, 70))))
    within(900, function() return not tank:IsUnitState('Attached') and tank:GetCurrentLayer() == 'Land' end)
    WaitTicks(5)
    local at = tank:GetPosition()
    local landed = not tank:IsUnitState('Attached')
    -- And there is where any order to unload at that place would set it down.
    IssueTransportLoad({ tank }, plane)
    within(600, function() return tank:IsUnitState('Attached') end)
    IssueTransportUnload({ plane }, beacon:GetPosition())
    within(900, function() return not tank:IsUnitState('Attached') and tank:GetCurrentLayer() == 'Land' end)
    WaitTicks(5)
    local again = tank:GetPosition()
    gate.row(landed and VDist2(at[1], at[3], again[1], again[3]) < 2 and away(at, 20, 70) < away(at, 40, 70),
        string.format('it is set down at the unit, %.1f from it, and an order to that place does the same within %.1f',
            away(at, 20, 70), VDist2(at[1], at[3], again[1], again[3])))

    -- FAF has an IssueToUnitX for many an IssueX. Each has to have one of ours behind it.
    local alone = {}
    for name, f in _G do
        if type(f) == 'function' and string.find(name, '^IssueToUnit') and
            not rawget(_G, 'Issue' .. string.sub(name, 12)) then
            table.insert(alone, name)
        end
    end
    gate.row(table.getn(alone) == 0, 'nothing is missing behind the orders to one unit: ' .. table.concat(alone, ' '))
    gate.done()
end)
