-- Who repairs an aircraft fills its tank as well (exe 0x005fcba8 to 0x005fcc41): FuelRechargeRate / FuelUseTime * 0.1 in each tick
-- from everyone, and half of it, as of the health, when it is hurt too. To be short of fuel is enough for an order (0x005ffd47), and
-- the order lasts until the tank is full (0x005fcd0f). A guard looks at the fuel (0x00619d91), but begins only when it is hurt (0x0061a605).
gate.want = 12
gate.ticks = 4000

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    brain:GiveStorage('Energy', 1000000)
    brain:GiveStorage('Mass', 1000000)
    ForkThread(function()
        while true do
            brain:GiveResource('Mass', 100000)
            brain:GiveResource('Energy', 100000)
            WaitTicks(1)
        end
    end)
    local ax, az = brain:GetArmyStartPos()
    local x, z = ax + 15, az + 15
    for _, prop in GetReclaimablesInRect(Rect(x - 20, z - 20, x + 20, z + 20)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    local function place(bp, dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local plane = place('uea0102', 0, 0)
    local help = { place('uel0208', 5, -2), place('uel0208', 5, 2) }
    WaitTicks(100)
    gate.row(plane:GetCurrentLayer() == 'Land', 'the aircraft is on the ground: ' .. plane:GetCurrentLayer())
    local physics, whole = plane:GetBlueprint().Physics, plane:GetMaxHealth()
    local each = physics.FuelRechargeRate / physics.FuelUseTime * 0.1

    local function near(a, b) return math.abs(a - b) <= math.max(math.abs(b) * 0.03, 0.000005) end
    local function set(fuel, body)
        plane:SetFuelRatio(fuel)
        plane:SetHealth(plane, whole * body)
    end
    local function at_work()
        for _, unit in help do if not unit:IsUnitState('Repairing') then return false end end
        return true
    end
    local function wait_for(ticks, test)
        for _ = 1, ticks do
            if test() then return true end
            WaitTicks(1)
        end
        return test()
    end
    local function gains(ticks)
        local fuel, body, tick = plane:GetFuelRatio(), plane:GetHealth(), GetGameTick()
        WaitTicks(ticks)
        ticks = GetGameTick() - tick
        return (plane:GetFuelRatio() - fuel) / ticks, (plane:GetHealth() - body) / ticks
    end

    set(0.3, 1)
    WaitTicks(3)
    local alone = gains(20)
    gate.row(alone > 0 and alone < each / 2, string.format('by itself it gains %.6f a tick, one who repairs should add %.6f', alone, each))

    IssueRepair(help, plane)
    gate.row(wait_for(100, at_work), 'an aircraft that is only short of fuel is repaired')
    WaitTicks(3) -- the first tick of work is not paid for yet
    local fuel = gains(20)
    gate.row(near(fuel - alone, each * 2), string.format('two add %.6f a tick', fuel - alone))
    plane:SetFuelRatio(1 - each * 20)
    WaitTicks(4)
    gate.row(at_work() and plane:GetFuelRatio() < 1, 'they go on until the tank is full')
    WaitTicks(20)
    gate.row(plane:GetFuelRatio() == 1 and table.getn(help[1]:GetCommandQueue()) == 0 and not help[1]:IsUnitState('Repairing'),
        'then the order is over')

    set(1, 0.1)
    IssueRepair(help, plane)
    wait_for(100, at_work)
    WaitTicks(3)
    local _, body = gains(10)
    gate.row(body > 0, string.format('with a full tank it gains %.3f health a tick', body))
    set(0.3, 0.1)
    WaitTicks(2)
    local half, slow = gains(10)
    gate.row(near(half - alone, each) and near(slow, body / 2), string.format('with an empty one half of each, %.6f and %.3f', half - alone, slow))
    IssueClearCommands(help)
    WaitTicks(5)

    set(0.3, 1)
    IssueGuard(help, plane)
    WaitTicks(60)
    gate.row(not at_work() and table.getn(help[1]:GetCommandQueue()) == 1, 'who guards it does not begin for the fuel alone')
    set(0.3, 0.9)
    gate.row(wait_for(60, at_work), 'but when it is hurt')
    gate.row(wait_for(200, function() return plane:GetHealth() == whole end), 'its health is back first')
    WaitTicks(10)
    gate.row(at_work() and plane:GetFuelRatio() < 1, string.format('and they stay until it has its fuel, now %.2f', plane:GetFuelRatio()))
    gate.done()
end)
