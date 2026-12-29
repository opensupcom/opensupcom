-- A guard of an engineer or a drone is over when there is nothing left to do for whom it guards
-- and another order waits behind it, and the next one begins then (exe 0x0061b21b, 0x006190d0).
-- Alone in the list it stays, unless it began while the building was unfinished or being
-- upgraded: that is one job (0x00618068). Who is none of the two, and a REBUILDER, stays.
gate.want = 27
gate.ticks = 16000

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
    -- Guards go for an enemy, and one of the others stands near there.
    for i = 2, table.getn(ArmyBrains) do SetAlliance(1, i, 'Ally') SetAlliance(i, 1, 'Ally') end
    WaitTicks(60)
    local here = {}
    local function place(bp, dx, dz)
        local unit = CreateUnitHPR(bp, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
        table.insert(here, unit)
        return unit
    end
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function clear()
        for _, unit in here do if not unit:BeenDestroyed() then unit:Destroy() end end
        here = {}
        for _, unit in GetUnitsInRect(Rect(x - 5, z - 5, x + 75, z + 75)) or {} do
            if unit:GetArmy() == 1 and not EntityCategoryContains(categories.COMMAND, unit) then unit:Destroy() end
        end
        WaitTicks(3)
    end
    place('ueb1105', 65, 65)
    place('ueb1106', 65, 60)
    here = {}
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
    local function orders(unit) return table.getn(unit:GetCommandQueue()) end
    local function hurt(unit, share) unit:SetRegenRate(0) unit:SetHealth(unit, unit:GetMaxHealth() * share) end
    local function whole(unit) return unit:GetHealth() >= unit:GetMaxHealth() end
    local function far(a, b)
        local p, q = a:GetPosition(), b.GetPosition and b:GetPosition() or b
        return VDist2(p[1], p[3], q[1], q[3])
    end
    local function built(id, at)
        for _, unit in GetUnitsInRect(Rect(at[1] - 1, at[3] - 1, at[1] + 1, at[3] + 1)) or {} do
            if unit:GetUnitId() == id and unit:GetFractionComplete() == 1 then return unit end
        end
    end
    local function strong(unit) unit:SetBuildRate(60) return unit end

    -- The list of the match: mend a building, put up another, go there.
    local function mends(name, id)
        local hall, worker = place('ueb1101', 20, 20), strong(place(id, 27, 20))
        WaitTicks(5)
        hurt(hall, 0.5)
        local new, there = spot(33, 33), spot(45, 20)
        IssueGuard({ worker }, hall)
        IssueBuildMobile({ worker }, new, 'ueb1101', {})
        IssueMove({ worker }, there)
        WaitTicks(3)
        gate.row(orders(worker) == 3 and not whole(hall), name .. ' guards a damaged building first, with ' .. orders(worker) .. ' orders')
        local mended = until_true(600, function() return whole(hall) end)
        local next = until_true(3, function() return orders(worker) == 2 end)
        gate.row(mended and next, 'it is whole after ' .. tostring(mended) .. ' ticks, and the next order begins '
            .. tostring(next and next - 1) .. ' ticks later: ' .. orders(worker) .. ' left')
        local done = until_true(900, function() return orders(worker) == 0 end)
        gate.row(done and built('ueb1101', new) and far(worker, there) < 2, 'the other is built and it went where it was to go: '
            .. orders(worker) .. ' orders left, ' .. far(worker, there) .. ' away')
        clear()
    end
    mends('an engineer', 'uel0105')
    mends('a commander', 'uel0001')

    -- Nothing to do: on in the same tick. Alone it stays, and mends whenever there is something.
    local hall, worker = place('ueb1101', 20, 20), strong(place('uel0105', 40, 20))
    WaitTicks(5)
    IssueGuard({ worker }, hall)
    IssueMove({ worker }, spot(40, 45))
    WaitTicks(2)
    gate.row(orders(worker) == 1 and worker:IsUnitState('Moving'), 'an undamaged one is not guarded with an order behind: ' .. orders(worker) .. ' left')
    until_true(300, function() return orders(worker) == 0 end)
    IssueGuard({ worker }, hall)
    WaitTicks(150)
    gate.row(orders(worker) == 1 and worker:GetGuardedUnit() == hall, 'alone in the list it guards it on: ' .. orders(worker))
    hurt(hall, 0.8)
    local mended = until_true(600, function() return whole(hall) end)
    WaitTicks(50)
    gate.row(mended and orders(worker) == 1, 'and mends it, and guards on: ' .. orders(worker))
    IssueMove({ worker }, spot(40, 45))
    WaitTicks(2)
    gate.row(orders(worker) == 1 and worker:IsUnitState('Moving'), 'until another order is given behind it: ' .. orders(worker))
    clear()

    -- A place to guard is no different.
    worker = place('uel0105', 20, 20)
    WaitTicks(5)
    IssueGuard({ worker }, spot(30, 20))
    WaitTicks(100)
    local alone = orders(worker)
    IssueMove({ worker }, spot(20, 40))
    WaitTicks(2)
    gate.row(alone == 1 and orders(worker) == 1 and worker:IsUnitState('Moving'), 'a place is guarded alone, and left for the next order: ' .. alone .. ', ' .. orders(worker))
    clear()

    -- One job: a building that is put up, by itself in the list. A factory has more to do for it.
    local function unfinished(id, dx, dz, stays)
        local maker, helper = strong(place('uel0105', dx + 9, dz)), strong(place('uel0105', dx - 9, dz))
        WaitTicks(5)
        IssueBuildMobile({ maker }, spot(dx, dz), id, {})
        until_true(200, function() return maker.UnitBeingBuilt end)
        local new = maker.UnitBeingBuilt
        IssueGuard({ helper }, new)
        WaitTicks(3)
        local before = orders(helper)
        until_true(1500, function() return new:GetFractionComplete() == 1 end)
        WaitTicks(5)
        gate.row(before == 1 and orders(helper) == (stays and 1 or 0), 'who guards a ' .. (stays and 'factory' or 'generator')
            .. ' that is being built has ' .. orders(helper) .. ' orders when it stands')
        clear()
    end
    unfinished('ueb1101', 30, 20, false)
    unfinished('ueb0101', 30, 30, true)

    -- An upgrade: who came for it is through with it, who was there before stays with what it became.
    local mex = place('ueb1103', 30, 20)
    local before, came, list = strong(place('uel0105', 24, 20)), strong(place('uel0105', 36, 20)), strong(place('uel0105', 30, 26))
    WaitTicks(5)
    IssueGuard({ before }, mex)
    WaitTicks(10)
    IssueUpgrade({ mex }, 'ueb1202')
    until_true(100, function() return mex:IsUnitState('Upgrading') end)
    IssueGuard({ came }, mex)
    IssueGuard({ list }, mex)
    IssueMove({ list }, spot(50, 50))
    WaitTicks(5)
    local next = mex.UnitBeingBuilt
    gate.row(orders(came) == 1 and orders(list) == 2 and next:GetFractionComplete() < 1, 'an upgrade is helped, also with an order behind: ' .. orders(list))
    until_true(3000, function() return mex:BeenDestroyed() end)
    WaitTicks(3)
    gate.row(next:GetFractionComplete() == 1 and orders(came) == 0, 'who came for the upgrade is free when it is done: ' .. orders(came))
    gate.row(orders(list) == 1 and list:IsUnitState('Moving'), 'who has another order goes on to it: ' .. orders(list))
    gate.row(orders(before) == 1 and before:GetGuardedUnit() == next, 'who guarded it before guards what it became: ' .. orders(before))
    clear()

    -- A factory: first up to it, then for as long as it has something on its pad.
    hall, worker = place('ueb0101', 20, 20), place('uel0105', 50, 20)
    WaitTicks(5)
    IssueGuard({ worker }, hall)
    IssueMove({ worker }, spot(50, 40))
    local nearest = 1e9
    local left = until_true(600, function() nearest = math.min(nearest, far(worker, hall)) return orders(worker) == 1 end)
    gate.row(left and left > 20 and nearest < 12, 'a factory at rest is gone up to, and left again: after ' .. tostring(left) .. ' ticks, ' .. nearest .. ' from it')
    until_true(600, function() return orders(worker) == 0 end)
    hall:SetBuildRate(3)
    IssueBuildFactory({ hall }, 'uel0201', 1)
    until_true(100, function() return hall.UnitBeingBuilt end)
    IssueGuard({ worker }, hall)
    IssueMove({ worker }, spot(50, 40))
    local helped = until_true(600, function() return worker:IsUnitState('Repairing') end)
    local product = hall.UnitBeingBuilt
    local held = orders(worker)
    left = until_true(3000, function() return orders(worker) == 1 end)
    gate.row(helped and held == 2 and left and product:GetFractionComplete() == 1, 'one at work is helped, and left when its tank is made: '
        .. held .. ' orders while it helps, ' .. product:GetFractionComplete() .. ' of the tank as it leaves')
    clear()

    -- An engineer with two buildings to put up, the first of them a walk away.
    local leader
    leader, worker = place('uel0105', 10, 20), place('uel0105', 10, 26)
    WaitTicks(5)
    IssueBuildMobile({ leader }, spot(45, 20), 'ueb1101', {})
    IssueBuildMobile({ leader }, spot(45, 40), 'ueb1101', {})
    IssueGuard({ worker }, leader)
    IssueMove({ worker }, spot(10, 50))
    local early, worked = false, false
    until_true(3000, function()
        early = early or (orders(worker) < 2 and orders(leader) > 0)
        worked = worked or worker:IsUnitState('Building')
        return orders(leader) == 0
    end)
    WaitTicks(3)
    gate.row(not early and worked, 'who guards an engineer stays while that has a building to put up, also on the way to it'
        .. (early and ': it left early' or '') .. (worked and '' or ': it did not help'))
    gate.row(orders(leader) == 0 and orders(worker) == 1, 'and goes when the last one stands: ' .. orders(worker) .. ' left')
    clear()

    -- Drones, sub-commanders and tanks.
    for _, id in { 'uea0001', 'uel0301', 'uel0201', 'uel0105' } do
        local guard, post = place(id, 26, 20), place('ueb1101', 20, 20)
        -- A drone that has no maker does not live long (exe 0x00624428).
        if EntityCategoryContains(categories.POD, guard) then guard:SetCreator(place('uel0001', 5, 5)) end
        WaitTicks(5)
        IssueGuard({ guard }, post)
        IssueMove({ guard }, spot(45, 45))
        WaitTicks(30)
        local kind = EntityCategoryContains(categories.REBUILDER, guard) and 'a rebuilder'
            or EntityCategoryContains(categories.POD, guard) and 'a drone'
            or EntityCategoryContains(categories.ENGINEER, guard) and 'an engineer' or 'no engineer'
        local want = (kind == 'a rebuilder' or kind == 'no engineer') and 2 or 1
        gate.row(orders(guard) == want, id .. ', ' .. kind .. ', has ' .. orders(guard) .. ' of its two orders after 30 ticks, expected ' .. want)
        clear()
    end

    -- The order to repair, by its button.
    hall, worker = place('ueb1101', 20, 20), strong(place('uel0105', 27, 20))
    WaitTicks(5)
    hurt(hall, 0.5)
    IssueRepair({ worker }, hall)
    IssueMove({ worker }, spot(45, 45))
    WaitTicks(5)
    held = orders(worker)
    mended = until_true(600, function() return whole(hall) end)
    WaitTicks(2)
    gate.row(held == 2 and mended and orders(worker) == 1 and worker:IsUnitState('Moving'), 'an order to repair is over when it is whole: ' .. held .. ' orders, then ' .. orders(worker))
    until_true(600, function() return orders(worker) == 0 end)
    IssueRepair({ worker }, hall)
    IssueMove({ worker }, spot(20, 45))
    WaitTicks(2)
    gate.row(orders(worker) == 1 and worker:IsUnitState('Moving'), 'and at once when nothing is broken: ' .. orders(worker) .. ' left')
    clear()
    gate.done()
end)
