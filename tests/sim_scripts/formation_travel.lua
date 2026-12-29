-- A group sent in formation travels as one. The fast wait for the slow, each keeps to its slot
-- beside the leader, and only the leader looks for a way. A platoon's patrol is such an order.
-- Units of one move without a formation go each at its own speed. And an order is carried out
-- also when it is to the place of the one before it.
gate.want = 12
gate.ticks = 6500

local function site(w, d)
    for z = 40, 984 - d, 8 do
        for x = 40, 984 - w, 8 do
            local good = true
            for dz = 0, d, 4 do
                for dx = 0, w, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x + dx, z + math.max(0, dz - 4))) < 1.5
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
    local x, z = site(36, 150)
    -- One of the others stands near there, and a patrol stops to fight.
    for i = 2, table.getn(ArmyBrains) do SetAlliance(1, i, 'Ally') end
    WaitTicks(60)
    local function at(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function place(bp, dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    -- Two that are slow and eight that are fast, the slow ones behind.
    local kinds = { 'uel0202', 'uel0202', 'uel0101', 'uel0101', 'uel0101', 'uel0101', 'uel0103', 'uel0103', 'uel0201', 'uel0201' }
    local function squad()
        local units = {}
        for i, bp in kinds do
            units[i] = place(bp, 8 + 4 * math.mod(i - 1, 5), 6 + 4 * math.floor((i - 1) / 5))
            units[i]:SetCanTakeDamage(false) -- a commander stands not far away
        end
        WaitTicks(10)
        return units
    end
    local function fastest(units)
        local slow, fast = 1e9, 0
        for _, unit in units do
            local v = unit:GetBlueprint().Physics.MaxSpeed
            slow, fast = math.min(slow, v), math.max(fast, v)
        end
        return slow, fast
    end
    -- How long the group is while its middle is on the way, and when each
    -- order is over; the ticks of the first and of the last.
    local function travel(units)
        local longest, first, last = 0, nil, nil
        for tick = 1, 1500 do
            WaitTicks(1)
            local left, near, far, middle = 0, 1e9, -1e9, 0
            for _, unit in units do
                local p = unit:GetPosition()[3] - z
                near, far, middle = math.min(near, p), math.max(far, p), middle + p / 10
                if table.getn(unit:GetCommandQueue()) > 0 then left = left + 1 end
            end
            if middle > 40 and middle < 100 then longest = math.max(longest, far - near) end
            if left < 10 and not first then first = tick end
            if left == 0 then last = tick break end
        end
        return longest, first, last
    end

    -- Paths asked for, and by how many of them.
    local function asked(units)
        local paths, who = 0, 0
        for _, unit in units do
            local n = gate.asked(unit)
            paths = paths + n
            if n > 0 then who = who + 1 end
        end
        return paths, who
    end

    local units = squad()
    local slow, fast = fastest(units)
    IssueMove(units, at(18, 140))
    local apart, first, last = travel(units)
    gate.row(last and fast > slow * 1.2, 'one move, no formation: ' .. slow .. ' and ' .. fast .. ' fast, spread over ' .. apart .. ', arrive from ' .. tostring(first) .. ' to ' .. tostring(last))
    local alone, alone_who = asked(units)
    for _, unit in units do unit:Destroy() end
    WaitTicks(2)

    units = squad()
    IssueFormMove(units, at(18, 140), 'AttackFormation', 0)
    local close, start, stop = travel(units)
    gate.row(stop, 'in formation: spread over ' .. close .. ', arrive from ' .. tostring(start) .. ' to ' .. tostring(stop))
    gate.row(stop and close < apart * 0.6, 'the group stays together on the way')
    gate.row(stop and stop - start < (last - first) * 0.6, 'and arrives together')
    -- No faster than the slowest can.
    gate.row(stop and stop > 130 / slow * 10 * 0.9, 'at the pace of the slowest: ' .. tostring(stop) .. ' ticks')
    local led, led_who = asked(units)
    gate.row(alone_who == 10 and led_who >= 1 and led < alone / 2,
        'the leader looks for the way: ' .. led .. ' paths for ' .. led_who .. ' of them, ' .. alone .. ' for ' .. alone_who .. ' without a formation')
    for _, unit in units do unit:Destroy() end
    WaitTicks(2)

    -- Point by point: who is at a point first does not run on to the next.
    units = squad()
    for _, dz in { 45, 80, 110, 140 } do IssueFormMove(units, at(18, dz), 'AttackFormation', 0) end
    local chained, one, all = travel(units)
    gate.row(all and chained < apart * 0.6 and all - one <= (stop - start) * 3, 'nor do three points on the way pull it apart: spread over ' .. chained .. ', arrive from ' .. tostring(one) .. ' to ' .. tostring(all))

    -- Stopped and sent to the same place again, as platoon scripts do all the
    -- time; here they are 130 away from it, and stay so for a moment.
    local function again(order, what)
        for _, unit in units do unit:Destroy() end
        WaitTicks(2)
        units = squad()
        order(units)
        WaitTicks(50)
        IssueClearCommands(units)
        order(units)
        WaitTicks(30)
        local kept, z1 = 0, units[1]:GetPosition()[3]
        for _, unit in units do if table.getn(unit:GetCommandQueue()) == 1 then kept = kept + 1 end end
        WaitTicks(40)
        local gone = units[1]:GetPosition()[3] - z1
        gate.row(kept == 10 and gone > 4, what .. ', stopped and given again: ' .. kept .. ' of 10 still have the order, one went on by ' .. gone)
    end
    again(function(u) IssueMove(u, at(18, 140)) end, 'a move')
    again(function(u) IssueFormMove(u, at(18, 140), 'AttackFormation', 0) end, 'a move in formation')
    for _, unit in units do unit:Destroy() end
    WaitTicks(2)

    -- A platoon patrols in formation too.
    units = squad()
    local brain = ArmyBrains[1]
    local platoon = brain:MakePlatoon('', '')
    brain:AssignUnitsToPlatoon(platoon, units, 'Attack', 'AttackFormation')
    platoon:Patrol(at(18, 100))
    platoon:Patrol(at(18, 20))
    local longest, reached = 0, false
    for tick = 1, 900 do
        WaitTicks(1)
        local near, far, middle = 1e9, -1e9, 0
        for _, unit in units do
            local p = unit:GetPosition()[3] - z
            near, far, middle = math.min(near, p), math.max(far, p), middle + p / 10
        end
        if middle > 40 and middle < 80 and not reached then longest = math.max(longest, far - near) end
        if middle > 90 then reached = true end
        if reached and middle < 60 then break end
    end
    local still = 0
    for _, unit in units do still = still + table.getn(unit:GetCommandQueue()) end
    gate.row(reached and longest < apart * 0.6, 'a platoon on patrol stays together: ' .. longest)
    gate.row(still >= 20, 'and goes round: ' .. still .. ' orders are left')
    -- The leader is lost: another takes over.
    units[1]:Destroy() units[10]:Destroy() units[9]:Destroy()
    -- All of them: any one may have to wait for a neighbour while they close up.
    local rest = { units[2], units[3], units[4], units[5], units[6], units[7], units[8] }
    local function middle()
        local sum = 0
        for _, unit in rest do sum = sum + unit:GetPosition()[3] / table.getn(rest) end
        return sum
    end
    local from = middle()
    WaitTicks(60)
    local gone = math.abs(middle() - from)
    gate.row(gone > 4, 'when some of them die the rest go on: ' .. gone)
    gate.done()
end)
