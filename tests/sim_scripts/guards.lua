-- Guards do not press on what they guard. Engineers take a place beside it each and stay there,
-- also when they are asked off a building site; the rest stand in a ring round it that goes
-- where it goes.
gate.want = 8
gate.ticks = 4000

local function site(w, d)
    for z = 40, 984 - d, 8 do
        for x = 40, 984 - w, 8 do
            local good = true
            for dz = 0, d, 4 do
                for dx = 0, w, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x + dx, z + math.max(0, dz - 4))) < 1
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
    local x, z = site(60, 120)
    -- One of the others stands near there, and guards go for an enemy.
    for i = 2, table.getn(ArmyBrains) do SetAlliance(1, i, 'Ally') end
    WaitTicks(60)
    local function at(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function place(bp, dx, dz)
        local unit = CreateUnitHPR(bp, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
        unit:SetCanTakeDamage(false)
        return unit
    end
    local function far(a, b)
        local p, q = a:GetPosition(), b:GetPosition()
        return VDist2(p[1], p[3], q[1], q[3])
    end
    local function spread(units)
        local nearest = 1e9
        for i, a in units do for j = i + 1, table.getn(units) do nearest = math.min(nearest, far(a, units[j])) end end
        return nearest
    end
    local function moving(units)
        local n = 0
        for _, unit in units do if unit:IsMoving() then n = n + 1 end end
        return n
    end

    -- Engineers and a factory.
    local hall = place('ueb0101', 20.5, 20.5)
    local helpers = {}
    for i = 1, 4 do helpers[i] = place('uel0105', 34 + i, 20) end
    WaitTicks(5)
    IssueGuard(helpers, hall)
    WaitTicks(200)
    local away = 0
    for _, unit in helpers do away = math.max(away, far(unit, hall)) end
    gate.row(away < 2 * helpers[1]:GetBlueprint().Economy.MaxBuildDistance + 6 and spread(helpers) >= 0.9 and moving(helpers) == 0,
        'four engineers beside a factory: at most ' .. away .. ' away, ' .. spread(helpers) .. ' from each other, ' .. moving(helpers) .. ' still moving')
    -- A site right where they stand, and clear of the factory's own ground. The building takes one
    -- ogrid, and that has to be one that somebody is in. Nothing lies on it that would have to be
    -- reclaimed first.
    local p = helpers[1]:GetPosition()
    local spot = at(math.floor(p[1] - x) + 1.5, math.floor(p[3] - z) + 0.5)
    for _, prop in GetReclaimablesInRect(Rect(spot[1] - 6, spot[3] - 6, spot[1] + 6, spot[3] + 6)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    local builder = place('uel0105', spot[1] - x + 8, spot[3] - z)
    WaitTicks(5)
    IssueBuildMobile({ builder }, spot, 'ueb1101', {})
    local begun
    for tick = 1, 700 do
        WaitTicks(1)
        if ArmyBrains[1]:GetListOfUnits(categories.ueb1101, false)[1] then begun = tick break end
    end
    gate.row(begun and begun > 20 and begun < 110, 'one asked off a site does not come back to it: the building is begun after ' .. tostring(begun) .. ' ticks')
    gate.row(table.getn(helpers[1]:GetCommandQueue()) == 1, 'and still guards')
    IssueClearCommands({ builder })

    -- Tanks and a commander that stands, then walks.
    local lord = place('uel0001', 20, 60)
    local tanks = {}
    for i = 1, 8 do tanks[i] = place('uel0201', 30 + 2 * i, 60) end
    WaitTicks(5)
    IssueGuard(tanks, lord)
    WaitTicks(250)
    local near, furthest = 1e9, 0
    for _, tank in tanks do near, furthest = math.min(near, far(tank, lord)), math.max(furthest, far(tank, lord)) end
    gate.row(spread(tanks) > 1.5 and near > 1.5, 'eight tanks round a commander: from ' .. near .. ' to ' .. furthest .. ' away, ' .. spread(tanks) .. ' from each other')
    gate.row(moving(tanks) == 0, moving(tanks) .. ' of them are still moving')
    -- On all sides of it, not all on one.
    local l, sides = lord:GetPosition(), {}
    for _, tank in tanks do
        local q = tank:GetPosition()
        sides[(q[1] > l[1] and 1 or 0) + (q[3] > l[3] and 2 or 0)] = true
    end
    gate.row(table.getsize(sides) >= 3, 'they stand on ' .. table.getsize(sides) .. ' of its four sides')
    IssueMove({ lord }, at(20, 110))
    local worst, over = 0, nil
    for tick = 1, 600 do
        WaitTicks(1)
        if tick > 100 and lord:IsMoving() then for _, tank in tanks do worst = math.max(worst, far(tank, lord)) end end
        if not lord:IsMoving() then over = tick break end
    end
    gate.row(over and worst < furthest + 12, 'they keep up when it walks: at most ' .. worst .. ' away')
    WaitTicks(150)
    furthest = 0
    for _, tank in tanks do furthest = math.max(furthest, far(tank, lord)) end
    gate.row(spread(tanks) > 1.5 and moving(tanks) == 0, 'and stand round it again: ' .. furthest .. ' away, ' .. spread(tanks) .. ' from each other, ' .. moving(tanks) .. ' moving')
    gate.done()
end)
