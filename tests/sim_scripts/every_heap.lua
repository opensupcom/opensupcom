-- An engineer on an attack-move or on a patrol leaves a point only when nothing is left to do
-- there. The original looks for something to do first, again in the tick in which the last
-- thing is done (exe 0x004092a5), and asks whether it has arrived only when a look has found
-- nothing (0x00622d42, 0x00622e24; FAF 0x0061c272). So it does not matter when a thing gets
-- there, or when there is room for it.
gate.want = 9
gate.ticks = 9000

-- Level dry ground w by d, and nothing on it.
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
    local brain = ArmyBrains[1]
    local rock
    for _, prop in GetReclaimablesInRect(Rect(0, 0, 1024, 1024)) do
        local bp = IsProp(prop) and EntityCategoryContains(categories.RECLAIMABLE, prop) and prop:GetBlueprint()
        if bp and bp.Economy and (bp.Economy.ReclaimMassMax or 0) > 0 then rock = bp.BlueprintId break end
    end
    local x, z = site(100, 60)
    for _, prop in GetReclaimablesInRect(Rect(x - 40, z - 40, x + 140, z + 100)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(30)
    local function at(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local points = { at(15.5, 30.5), at(50.5, 30.5), at(85.5, 30.5) }
    -- A heap of nine: one on the point, the others round it.
    local function heap(point)
        local stones = {}
        for dz = -2, 2, 2 do
            for dx = -2, 2, 2 do
                local p = at(point[1] - x + dx, point[3] - z + dz)
                local prop = CreatePropHPR(rock, p[1], p[2], p[3], 0, 0, 0)
                prop.GetReclaimCosts = function() return 0.5, 0, 1 end
                prop.MaxMassReclaim, prop.MassReclaim = 1, 1
                prop.MaxEnergyReclaim, prop.EnergyReclaim = 0, 0
                table.insert(stones, prop)
            end
        end
        return stones
    end
    local function left(stones)
        local n = 0
        for _, prop in stones do if not prop:BeenDestroyed() then n = n + 1 end end
        return n
    end
    -- Which of the points its order leads to; nil without one.
    local function under_way_to(unit)
        local order = unit:GetCommandQueue()[1]
        if not order then return nil end
        for i, p in points do if math.abs(order.x - p[1]) + math.abs(order.z - p[3]) < 2 then return i end end
    end

    -- There is always room in the stores.
    local function empty()
        brain:TakeResource('Mass', brain:GetEconomyStored('MASS'))
        brain:TakeResource('Energy', brain:GetEconomyStored('ENERGY'))
    end
    local function away(unit, p)
        local q = unit:GetPosition()
        return math.sqrt((q[1] - p[1]) * (q[1] - p[1]) + (q[3] - p[3]) * (q[3] - p[3]))
    end

    for _, case in {
        { 'an attack-move', IssueAggressiveMove, false },
        { 'a patrol', IssuePatrol, false },
        -- The heap gets there while it takes its last steps.
        { 'an attack-move, the heaps late,', IssueAggressiveMove, true },
        { 'a patrol, the heaps late,', IssuePatrol, true },
    } do
        local name, issue, late = unpack(case)
        local start = at(3.5, 30.5)
        local engineer = CreateUnitHPR('uel0105', 'ARMY_1', start[1], start[2], start[3], 0, 0, 0)
        local heaps = {}
        if not late then for i, p in points do heaps[i] = heap(p) end end
        WaitTicks(5)
        empty()
        for _, p in points do issue({ engineer }, p) end
        WaitTicks(1)
        local now, behind = under_way_to(engineer), {}
        for _ = 1, 2500 do
            empty()
            local next = under_way_to(engineer)
            if now and next ~= now and not behind[now] then behind[now] = heaps[now] and left(heaps[now]) or 'no heap' end
            now = next
            if now and not heaps[now] and away(engineer, points[now]) < 0.7 then heaps[now] = heap(points[now]) end
            if behind[1] and behind[2] and behind[3] then break end
            WaitTicks(1)
        end
        gate.row(behind[1] == 0 and behind[2] == 0 and behind[3] == 0, name .. ' leaves nothing behind at its points: '
            .. tostring(behind[1]) .. ', ' .. tostring(behind[2]) .. ', ' .. tostring(behind[3]) .. ' of 9')
        local orders = table.getn(engineer:GetCommandQueue())
        if issue == IssuePatrol then
            gate.row(orders == 3, 'and goes round: ' .. orders)
        else
            gate.row(orders == 0, 'and ends: ' .. orders)
        end
        engineer:Destroy()
        for _, stones in heaps do for _, prop in stones do if not prop:BeenDestroyed() then prop:Destroy() end end end
        WaitTicks(5)
    end

    -- Without room for it a stone is nothing to do, and it goes on.
    local engineer = CreateUnitHPR('uel0105', 'ARMY_1', points[1][1] - 0.5, points[1][2], points[1][3] - 0.5, 0, 0, 0)
    local stones = heap(points[1])
    local function fill()
        brain:GiveResource('Mass', 100000)
        brain:GiveResource('Energy', 100000)
    end
    fill()
    WaitTicks(5)
    for _, p in points do IssueAggressiveMove({ engineer }, p) end
    for _ = 1, 600 do
        fill()
        WaitTicks(1)
        if table.getn(engineer:GetCommandQueue()) == 0 then break end
    end
    gate.row(left(stones) == 9 and table.getn(engineer:GetCommandQueue()) == 0,
        'with full stores it leaves them and gets to its end: ' .. left(stones) .. ' left')
    gate.done()
end)
