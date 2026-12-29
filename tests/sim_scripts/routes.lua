-- Units route around what is built as bodies, not as points. Every step of every unit, and
-- every path, is held against the rule "may this footprint stand here": see gate.steps and
-- gate.routes.
gate.want = 10
gate.ticks = 14000

-- Ground w by d that a tank could walk all over with nobody on it, or water at
-- least `deep` deep.
local below, tank = 40
local function site(w, d, deep)
    for z = deep and 40 or below, 984 - d, 8 do
        for x = 40, 984 - w, 8 do
            local good = true
            for dz = 0, d, 2 do
                for dx = 0, w, 2 do
                    local px, pz = x + dx, z + dz
                    if deep then good = GetSurfaceHeight(px, pz) - GetTerrainHeight(px, pz) > deep
                    else good = gate.may_stand(tank, px + 0.5, pz + 0.5) and gate.may_stand(tank, px + 1.5, pz + 1.5) end
                    if not good then break end
                end
                if not good then break end
            end
            if good and table.getn(GetUnitsInRect(Rect(x, z, x + w, z + d)) or {}) == 0 then
                if not deep then below = z + d + 8 end
                for _, prop in GetReclaimablesInRect(Rect(x, z, x + w, z + d)) or {} do
                    if IsProp(prop) then prop:Destroy() end
                end
                return x, z
            end
        end
    end
    error('no site')
end
local function at(x, z) return { x, GetSurfaceHeight(x, z), z } end
local function place(bp, x, z, army, facing)
    local unit = CreateUnitHPR(bp, army or 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, facing or 0, 0)
    unit:SetCanTakeDamage(false)
    unit:SetCanBeKilled(false)
    return unit
end
-- Ticks until every order has ended; the last value is how many never did.
local function wait_for(units, limit)
    local t = 0
    while t < limit do
        local left = 0
        for _, u in units do if table.getn(u:GetCommandQueue()) > 0 then left = left + 1 end end
        if left == 0 then return t, 0 end
        WaitTicks(1)
        t = t + 1
        if t == limit then return t, left end
    end
end
local function near(unit, x, z, reach)
    local p = unit:GetPosition()
    return math.abs(p[1] - x) <= reach and math.abs(p[3] - z) <= reach
end
local function gone(units)
    for _, u in units do u:Destroy() end
    WaitTicks(3)
end

ForkThread(function()
    WaitTicks(1)
    for _, army in ListArmies() do
        if army ~= 'ARMY_1' then SetAlliance('ARMY_1', army, 'Ally') end
    end
    WaitTicks(60)

    tank = place('uel0201', 20, 20)
    -- A crowd over open ground and through three factories, each straight ahead
    -- to a place of its own, or four to a place.
    local x, z = site(76, 100)
    local function crowd(bp, rows)
        local units, goal = {}, {}
        for i = 0, 23 do
            local ux, row = x + 38.5 + (math.mod(i, 6) - 2.5) * 3, math.floor(i / 6)
            table.insert(units, place(bp, ux, z + 6.5 + row * 3))
            table.insert(goal, { ux, z + 82.5 + (rows and row * 3 or 0) })
        end
        WaitTicks(2)
        for i, unit in units do IssueMove({ unit }, at(goal[i][1], goal[i][2])) end
        local ticks, stuck = wait_for(units, 1500)
        local there = 0
        for i, unit in units do if near(unit, goal[i][1], goal[i][2], 1) then there = there + 1 end end
        gone(units)
        return ticks, there, stuck
    end
    local open_ticks, open_there = crowd('uel0201', true)
    local halls = {}
    for i = -1, 1 do table.insert(halls, place('ueb0101', x + 38.5 + i * 9, z + 50.5)) end
    WaitTicks(2)
    local ticks, there = crowd('uel0201', true)
    gate.row(open_there == 24 and there == 24 and ticks < open_ticks * 2,
        '24 tanks through three factories: ' .. there .. ' arrive in ' .. ticks .. ' ticks, ' .. open_ticks .. ' over open ground')
    local shared, _, stuck = crowd('uel0201', false)
    gate.row(stuck == 0, 'four to a place: ' .. stuck .. ' orders never end, the last after ' .. shared .. ' ticks')

    -- One that walks over buildings does.
    local giant = place('ual0401', x + 38.5, z + 20.5)
    WaitTicks(2)
    IssueMove({ giant }, at(x + 38.5, z + 80.5))
    local over, widest = 0, 0
    for _ = 1, 900 do
        if table.getn(giant:GetCommandQueue()) == 0 then break end
        local p = giant:GetPosition()
        if gate.taken(math.floor(p[1]), math.floor(p[3])) then over = over + 1 end
        widest = math.max(widest, math.abs(p[1] - (x + 38.5)))
        WaitTicks(1)
    end
    gate.row(over > 0 and widest < 2 and near(giant, x + 38.5, z + 80.5, 3),
        'a colossus goes over them: ' .. over .. ' ticks on top, ' .. widest .. ' aside')
    gone({ giant })
    gone(halls)

    -- Two armies meet in a lane: they pass or they stop.
    x, z = site(76, 100)
    local walls = {}
    for i = 0, 9 do
        table.insert(walls, place('ueb0101', x + 33.5, z + 27.5 + 5 * i))
        table.insert(walls, place('ueb0101', x + 43.5, z + 27.5 + 5 * i))
    end
    local blues, reds = {}, {}
    for i = 0, 7 do
        local ux = x + 35.5 + math.mod(i, 4) * 2
        table.insert(blues, place('uel0201', ux, z + 8.5 + math.floor(i / 4) * 3))
        table.insert(reds, place('url0107', ux, z + 90.5 - math.floor(i / 4) * 3, 'ARMY_2', math.pi))
    end
    WaitTicks(2)
    IssueMove(blues, at(x + 38.5, z + 92.5))
    IssueMove(reds, at(x + 38.5, z + 6.5))
    local _, b = wait_for(blues, 1500)
    local _, r = wait_for(reds, 600)
    gate.row(b == 0 and r == 0, 'two armies in a lane four wide: ' .. b .. ' and ' .. r .. ' orders never ended')
    gone(blues) gone(reds)

    -- A lane nobody fits through is not tried; one that fits is.
    table.insert(walls, place('ueb0101', x + 38.5, z + 52.5))
    WaitTicks(2)
    local scout = place('uel0201', x + 38.5, z + 10.5)
    WaitTicks(2)
    IssueMove({ scout }, at(x + 38.5, z + 90.5))
    local inside = 0
    for _ = 1, 900 do
        if table.getn(scout:GetCommandQueue()) == 0 then break end
        local p = scout:GetPosition()
        if p[3] > z + 27 and p[3] < z + 75 and math.abs(p[1] - x - 38.5) < 3 then inside = inside + 1 end
        WaitTicks(1)
    end
    gate.row(inside == 0 and near(scout, x + 38.5, z + 90.5, 1), 'a closed lane is walked round: ' .. inside .. ' ticks in it')
    gone({ scout })
    gone(walls)

    -- Ships keep to the depth their footprint asks for.
    local wx, wz = site(40, 40, 6)
    local ship = place('ues0302', wx + 20, wz + 20)
    WaitTicks(2)
    local sx, sz -- the nearest shore
    for ring = 20, 400, 4 do
        for _, d in { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } } do
            local px, pz = wx + 20 + d[1] * ring, wz + 20 + d[2] * ring
            if not sx and px > 20 and pz > 20 and px < 1000 and pz < 1000 and GetSurfaceHeight(px, pz) == GetTerrainHeight(px, pz) then sx, sz = px, pz end
        end
        if sx then break end
    end
    IssueMove({ ship }, at(sx, sz))
    local shallow = 1e9
    local spent, still = 0, false
    while spent < 2500 and table.getn(ship:GetCommandQueue()) > 0 do
        local p, foot = ship:GetPosition(), ship:GetBlueprint().Footprint
        local cx, cz = math.floor(p[1] - foot.SizeX / 2 + 0.5), math.floor(p[3] - foot.SizeZ / 2 + 0.5)
        for dz = 0, foot.SizeZ do
            for dx = 0, foot.SizeX do
                shallow = math.min(shallow, GetSurfaceHeight(cx + dx, cz + dz) - GetTerrainHeight(cx + dx, cz + dz))
            end
        end
        WaitTicks(1)
        spent = spent + 1
    end
    local needs = ship:GetBlueprint().Footprint.MinWaterDepth
    gate.row(sx and shallow >= needs and table.getn(ship:GetCommandQueue()) == 0,
        'a battleship sent ashore stays in ' .. shallow .. ' of water, needs ' .. needs)
    gone({ ship })

    -- A building begun on top of a parked unit lets it out.
    x, z = site(40, 40)
    local buried = place('uel0201', x + 20.5, z + 20.5)
    local hall = place('ueb0101', x + 20.5, z + 20.5)
    WaitTicks(2)
    local stood = gate.may_stand(buried, x + 20.5, z + 20.5)
    IssueMove({ buried }, at(x + 20.5, z + 35.5))
    wait_for({ buried }, 300)
    gate.row(not stood and near(buried, x + 20.5, z + 35.5, 1), 'a unit under a new factory walks out')
    -- One that is sent into it goes to its wall and stops.
    IssueMove({ buried }, at(x + 20.5, z + 20.5))
    local _, forever = wait_for({ buried }, 600)
    local p = buried:GetPosition()
    gate.row(forever == 0 and gate.may_stand(buried, p[1], p[3]) and near(buried, x + 20.5, z + 20.5, 5),
        'and one sent into it stops at the wall')

    local steps, bad, sample = gate.steps()
    gate.row(steps > 1000 and bad == 0, steps .. ' steps of all units, ' .. bad .. ' onto ground they may not stand on ' .. sample)
    local routes, wrong, which = gate.routes()
    gate.row(routes > 50 and wrong == 0, routes .. ' paths, ' .. wrong .. ' with a step their unit may not take ' .. which)
    gate.done()
end)
