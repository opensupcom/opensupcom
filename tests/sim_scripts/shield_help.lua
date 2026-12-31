-- An engineer that repairs or guards what carries a shield mends the shield as well (exe 0x005fca59 to 0x005fcb9e, the guard
-- 0x00619dc5, the end 0x005fcd4b): in each tick it gets RegenRate * 0.1 * BuildRate / RegenAssistMult from everyone who works on
-- it. Are both hurt, each gets half. FAF's patches: as much as the army has paid for, and nothing for a shield that is off.
gate.want = 21
gate.ticks = 6000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1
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
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    brain:GiveStorage('Energy', 1000000)
    brain:GiveStorage('Mass', 1000000)
    -- What there is of mass in each tick: all one could want, or `ration`.
    local ration
    ForkThread(function()
        while true do
            brain:GiveResource('Energy', 100000)
            if ration then brain:TakeResource('Mass', brain:GetEconomyStored('MASS')) end
            brain:GiveResource('Mass', ration or 100000)
            WaitTicks(1)
        end
    end)
    local dome = place('ueb4202', 'ARMY_1', 20, 20)
    local faf = dome.Blueprint ~= nil
    local foe = place('uel0201', 'ARMY_2', 38, 38)
    foe:SetFireState(1)
    WaitTicks(30)
    local shield = dome.MyShield
    local help = {}
    for i = 1, 4 do help[i] = place('uel0208', 'ARMY_1', 25, 11 + i * 4) end
    local first = help[1]
    WaitTicks(5)
    local most, whole = shield:GetMaxHealth(), dome:GetMaxHealth()
    local each = shield.RegenRate * 0.1 * first:GetBuildRate() / (dome:GetBlueprint().Defense.Shield.RegenAssistMult or 1)
    gate.row(each > 0 and shield:IsOn(), string.format('an engineer has %.3f a tick for this shield of %d', each, most))

    local function near(a, b, part) return math.abs(a - b) <= math.max(math.abs(b) * (part or 0.02), 0.001) end
    local function set(cover, body)
        shield:SetHealth(shield, most * cover)
        dome:SetHealth(dome, whole * body)
    end
    local function wait_for(ticks, test)
        for _ = 1, ticks do
            if test() then return true end
            WaitTicks(1)
        end
        return test()
    end
    local function all_at_work()
        for _, unit in help do if not unit:IsUnitState('Repairing') then return false end end
        return true
    end
    -- What the shield and the building gain in a tick, from now on.
    local function gains(ticks)
        local cover, body, tick = shield:GetHealth(), dome:GetHealth(), GetGameTick()
        WaitTicks(ticks)
        ticks = GetGameTick() - tick
        return (shield:GetHealth() - cover) / ticks, (dome:GetHealth() - body) / ticks
    end
    local function halt()
        IssueClearCommands(help)
        WaitTicks(5)
    end

    set(0.3, 1)
    local cover = gains(20)
    gate.row(cover == 0, 'while nobody helps it gains ' .. cover)

    -- One that is told to, from beginning to end.
    local heard = {}
    for _, name in { 'OnStartBuild', 'OnStopBuild' } do
        local shipped, called = first[name], name
        first[name] = function(self, what, order)
            table.insert(heard, called .. ' ' .. tostring(order))
            return shipped(self, what, order)
        end
    end
    IssueRepair({ first }, dome)
    wait_for(100, function() return shield:GetHealth() > most * 0.3 end)
    cover = gains(20)
    gate.row(near(cover, each), string.format('one that repairs gives it %.3f a tick', cover))
    gate.row(first:GetWorkProgress() == 1 and first:GetConsumptionPerSecondMass() > 0,
        'its bar shows the health of the building, ' .. first:GetWorkProgress() .. ', and it asks for ' .. first:GetConsumptionPerSecondMass() .. ' mass')
    local asks = first:GetConsumptionPerSecondMass()
    shield:SetHealth(shield, most - each * 10)
    WaitTicks(5)
    gate.row(first:IsUnitState('Repairing') and shield:GetHealth() < most, 'it goes on until the shield is whole')
    WaitTicks(12)
    gate.row(shield:GetHealth() == most and table.getn(first:GetCommandQueue()) == 0 and not first:IsUnitState('Repairing'),
        'then its order is over')
    gate.row(table.concat(heard, ', ') == 'OnStartBuild Repair, OnStopBuild Repair',
        'its script hears: ' .. table.concat(heard, ', '))

    -- Several, who only guard it.
    IssueGuard(help, dome)
    WaitTicks(40)
    gate.row(not first:IsUnitState('Repairing'), 'who guards a whole shield does nothing')
    set(0.3, 1)
    gate.row(wait_for(200, all_at_work), 'and begins by itself when it is hurt')
    cover = gains(20)
    gate.row(near(cover, each * 4), string.format('four give it %.3f a tick', cover))

    -- The building as well.
    set(1, 0.2)
    WaitTicks(3)
    local _, body = gains(20)
    gate.row(body > 0 and first:GetWorkProgress() < 0.9 and near(first:GetWorkProgress(), dome:GetHealth() / whole, 0.05),
        string.format('the building alone gains %.3f a tick, and the bar shows %.2f', body, first:GetWorkProgress()))
    gate.row(first:GetConsumptionPerSecondMass() == asks, 'that costs as much as the shield, ' .. asks)
    set(0.3, 0.2)
    WaitTicks(3)
    local half, slow = gains(20)
    gate.row(near(half, each * 2) and near(slow, body / 2), string.format('both together get half each, %.3f and %.3f', half, slow))

    -- Too little mass. The scripts have their turn after the orders, so the share is that of the last tick's work.
    set(0.3, 1)
    WaitTicks(5)
    ration = asks * 4 / 10 / 3
    WaitTicks(10)
    local before, share = shield:GetHealth(), 0
    for _ = 1, 40 do
        WaitTicks(1)
        for _, unit in help do share = share + unit:GetResourceConsumed() end
    end
    cover = shield:GetHealth() - before
    share = share / 160
    ration = nil
    gate.row(share > 0.1 and share < 0.7, string.format('the army can pay for %.2f of the work', share))
    gate.row(near(cover / 40, each * 4 * (faf and share or 1), 0.05), string.format('the shield gains %.2f of the whole', cover / 40 / (each * 4)))
    WaitTicks(5)

    -- Hit by somebody: the scripts show its health in the bar over the building.
    set(1, 1)
    WaitTicks(5)
    shield:OnDamage(foe, most * 0.4, Vector(0, 0, 1), 'Normal')
    WaitTicks(12)
    local ratio = shield:GetHealth() / most
    gate.row(ratio < 1 and near(dome:GetShieldRatio(), ratio, 0.02) and all_at_work(),
        string.format('after a hit the bar shows %.3f, and it has %.3f', dome:GetShieldRatio(), ratio))

    -- Switched off.
    halt()
    dome:DisableShield()
    WaitTicks(15)
    set(0.3, 1)
    IssueRepair({ first }, dome)
    WaitTicks(60)
    gate.row(shield:GetHealth() == most * 0.3 and table.getn(first:GetCommandQueue()) == 0, 'nobody mends a shield that is off, if that is all there is')
    IssueGuard(help, dome)
    WaitTicks(40)
    gate.row(shield:GetHealth() == most * 0.3 and not first:IsUnitState('Repairing'), 'nor does a guard')
    set(0.3, 0.2)
    wait_for(200, all_at_work)
    half, slow = gains(20)
    if faf then
        gate.row(half == 0 and near(slow, body), string.format('off, with a hurt building: %.3f, and the building gets all, %.3f', half, slow))
    else
        gate.row(near(half, each * 2) and near(slow, body / 2), string.format('off, with a hurt building: still %.3f and %.3f', half, slow))
    end

    -- Shot down: nothing until it is up again by itself.
    halt()
    set(1, 1)
    dome:EnableShield()
    gate.row(wait_for(600, function() return shield:IsOn() end), 'it is on again')
    IssueGuard(help, dome)
    WaitTicks(20)
    shield:OnDamage(foe, most * 2, Vector(0, 0, 1), 'Normal')
    WaitTicks(40)
    gate.row(not shield:IsOn() and shield:GetHealth() == 0 and not first:IsUnitState('Repairing'),
        'one that is down has ' .. shield:GetHealth() .. ' and is left alone')
    gate.done()
end)
