-- An order in formation is over for the whole group at once, when everybody stands near his
-- place: within twice the largest footprint (exe 0x005a2481 to 0x005a27e9, FAF the same code).
-- Who comes first waits there (0x00620120), and is on that order until the last one comes. Who
-- goes without a formation ends by himself.
gate.want = 13
gate.ticks = 14000

local function site(w, d)
    for z = 40, 984 - d, 8 do
        for x = 40, 984 - w, 8 do
            local good = true
            for dz = 0, d, 4 do
                for dx = 0, w, 4 do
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
    for i = 2, table.getn(ArmyBrains) do SetAlliance(1, i, 'Ally') end
    local x, z = site(40, 100)
    for _, prop in GetReclaimablesInRect(Rect(x - 40, z - 40, x + 80, z + 140)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(60)
    local function at(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function orders(unit) return table.getn(unit:GetCommandQueue()) end
    -- Eight, and one of them far behind the others.
    local function group()
        local units = {}
        for i = 1, 8 do
            local p = at(8 + 3 * i, i == 1 and 4 or 40)
            units[i] = CreateUnitHPR('uel0201', 'ARMY_1', p[1], p[2], p[3], 0, 0, 0)
        end
        WaitTicks(10)
        return units
    end
    -- The ticks in which their first order is over, for the first of them and the last.
    local function first_order(units)
        local had, over, first, last = {}, {}, nil, nil
        for i, unit in units do had[i] = orders(unit) end
        for tick = 1, 1500 do
            WaitTicks(1)
            local open = 0
            for i, unit in units do
                local order = unit:GetCommandQueue()[1]
                if not over[i] and (orders(unit) < had[i] or (unit.point and math.abs(order.z - unit.point) > 1)) then
                    over[i], first, last = true, first or tick, tick
                end
                if not over[i] then open = open + 1 end
            end
            if open == 0 then return first, last end
        end
        return nil, nil
    end
    local function spread(units, dz)
        local most = 0
        for _, unit in units do
            local p = unit:GetPosition()
            most = math.max(most, math.abs(p[3] - z - dz))
        end
        return most
    end

    for _, case in {
        { 'a move', IssueFormMove, 0 },
        { 'an attack-move', IssueFormAggressiveMove, 6 },
        { 'a patrol', IssueFormPatrol, 6 },
    } do
        local name, issue, within = unpack(case)
        local units = group()
        issue(units, at(20, 80), 'AttackFormation', 0)
        if issue == IssueFormPatrol then
            issue(units, at(20, 20), 'AttackFormation', 0)
            for _, unit in units do unit.point = z + 80 end
        end
        local first, last = first_order(units)
        gate.row(first and last - first <= within, name .. ' in formation is over for all of them at once: from tick '
            .. tostring(first) .. ' to ' .. tostring(last))
        gate.row(first and spread(units, 80) < 16, 'and they are all there then, within ' .. spread(units, 80))
        for _, unit in units do unit:Destroy() end
        WaitTicks(5)
    end

    -- While one is held back the others wait in their places. It is not the one that leads,
    -- or nobody would get there.
    local there, waiting, first, last
    for held = 1, 8 do
        local units = group()
        units[held]:SetImmobile(true)
        IssueFormMove(units, at(20, 80), 'AttackFormation', 0)
        WaitTicks(400)
        there, waiting = 0, 0
        for i, unit in units do
            if i ~= held and math.abs(unit:GetPosition()[3] - z - 80) < 16 then
                there = there + 1
                waiting = waiting + orders(unit)
            end
        end
        if there == 7 then
            units[held]:SetImmobile(false)
            first, last = first_order(units)
        end
        for _, unit in units do unit:Destroy() end
        WaitTicks(5)
        if there == 7 then break end
    end
    gate.row(there == 7 and waiting == 7, 'while one is held back the others wait, ' .. there .. ' of them with ' .. waiting .. ' orders')
    gate.row(first and first == last, 'and all are done when it comes: ' .. tostring(first) .. ' to ' .. tostring(last))

    -- One that dies is not waited for.
    local units = group()
    IssueFormMove(units, at(20, 80), 'AttackFormation', 0)
    WaitTicks(150)
    units[1]:Kill()
    table.remove(units, 1)
    first, last = first_order(units)
    gate.row(first and first == last, 'without the one that was killed they are there: ' .. tostring(first) .. ' to ' .. tostring(last))
    for _, unit in units do unit:Destroy() end
    WaitTicks(5)

    -- Nor is one that is shut in, and so has left the order: not with a patrol either, where
    -- the point it has left lies at the end of its list.
    for _, case in { { 'a move', IssueFormMove }, { 'a patrol', IssueFormPatrol } } do
        local name, issue = unpack(case)
        units = group()
        local shut = table.remove(units, 1)
        local p, walls = shut:GetPosition(), {}
        for dx = -3, 3 do
            for dz = -3, 3 do
                if math.max(math.abs(dx), math.abs(dz)) == 3 then
                    table.insert(walls, CreateUnitHPR('ueb5101', 'ARMY_1',
                        math.floor(p[1]) + dx + 0.5, p[2], math.floor(p[3]) + dz + 0.5, 0, 0, 0))
                end
            end
        end
        WaitTicks(5)
        local all = { shut, unpack(units) }
        issue(all, at(20, 80), 'AttackFormation', 0)
        if issue == IssueFormPatrol then
            issue(all, at(20, 20), 'AttackFormation', 0)
            for _, unit in units do unit.point = z + 80 end
        end
        first, last = first_order(units)
        p = shut:GetPosition()
        gate.row(first and first == last and p[3] < z + 12, name .. ' without the one that is shut in is over for the others: '
            .. tostring(first) .. ' to ' .. tostring(last))
        for _, unit in all do unit:Destroy() end
        for _, wall in walls do wall:Destroy() end
        WaitTicks(5)
    end

    -- Nor is one that has left the way to fight. Seven may shoot at
    -- aircraft only. It is not the one that leads: the others would follow it.
    local fights, rest
    for fighter = 1, 8 do
        units = {}
        for i = 1, 8 do
            local p = at(8 + 3 * i, 20)
            units[i] = CreateUnitHPR('uel0201', 'ARMY_1', p[1], p[2], p[3], 0, 0, 0)
            for w = 1, i == fighter and 0 or units[i]:GetWeaponCount() do
                units[i]:GetWeapon(w):SetValidTargetsForCurrentLayer('Air')
            end
        end
        local p = at(32, 76)
        local foe = CreateUnitHPR('ueb1101', 'ARMY_2', p[1], p[2], p[3], 0, 0, 0)
        foe:SetCanTakeDamage(false)
        WaitTicks(10)
        SetAlliance(1, 2, 'Enemy')
        IssueFormAggressiveMove(units, at(12, 80), 'AttackFormation', 0)
        WaitTicks(450)
        fights, rest = units[fighter]:IsUnitState('Attacking') and orders(units[fighter]) == 1, 0
        for i, unit in units do if i ~= fighter then rest = rest + orders(unit) end end
        SetAlliance(1, 2, 'Ally')
        for _, unit in units do unit:Destroy() end
        foe:Destroy()
        WaitTicks(5)
        if fights and rest == 0 then break end
    end
    gate.row(fights and rest == 0, 'nor for the one that fights: it fights on, and the other seven have ' .. rest .. ' orders')

    -- Nor is anybody without a formation.
    units = group()
    IssueMove(units, at(20, 80))
    first, last = first_order(units)
    gate.row(first and last - first > 60, 'without a formation each ends by himself: ' .. tostring(first) .. ' to ' .. tostring(last))
    gate.done()
end)
