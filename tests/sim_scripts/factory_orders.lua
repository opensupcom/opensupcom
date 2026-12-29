-- A factory has a list of orders for what it builds. IssueFactoryRallyPoint adds to it,
-- IssueClearFactoryCommands empties it, and every product carries all of them out in turn. The
-- factory's own work is not touched by any of it.
gate.want = 9
gate.ticks = 2500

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
    local x, z = site(70)
    WaitTicks(30)
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function away(unit, p)
        local q = unit:GetPosition()
        return VDist2(q[1], q[3], p[1], p[3])
    end
    local at = spot(20.5, 20.5)
    local hall = CreateUnitHPR('ueb0101', 'ARMY_1', at[1], at[2], at[3], 0, 0, 0)
    local brain = ArmyBrains[1]
    ForkThread(function()
        while true do
            brain:GiveResource('MASS', 1000)
            brain:GiveResource('ENERGY', 5000)
            WaitTicks(5)
        end
    end)
    WaitTicks(5)

    IssueBuildFactory({ hall }, 'uel0201', 1)
    local first, second = spot(60, 20), spot(60, 60)
    IssueClearFactoryCommands({ hall })
    gate.row(hall:GetRallyPoint() == nil, 'an emptied list has no rally point')
    IssueFactoryRallyPoint({ hall }, first)
    IssueFactoryRallyPoint({ hall }, second)
    local rally = hall:GetRallyPoint()
    gate.row(rally and VDist2(rally[1], rally[3], first[1], first[3]) < 0.01, 'the rally point is where the first of them goes')
    gate.row(table.getn(hall:GetCommandQueue()) == 1, 'its production is as it was: ' .. table.getn(hall:GetCommandQueue()))

    local function product()
        for _ = 1, 900 do
            for _, unit in GetUnitsInRect(Rect(at[1] - 6, at[3] - 6, at[1] + 6, at[3] + 8)) or {} do
                if unit ~= hall and unit:GetFractionComplete() == 1 and not unit.seen then
                    unit.seen = true
                    return unit
                end
            end
            WaitTicks(1)
        end
    end
    local tank = product()
    gate.row(tank ~= nil, 'a tank is built')
    WaitTicks(2)
    local queue = tank:GetCommandQueue()
    local n = table.getn(queue)
    gate.row(n >= 2 and math.abs(queue[n - 1].x - first[1]) < 0.01 and math.abs(queue[n].z - second[3]) < 0.01,
        'and has both orders, last in its queue: ' .. n)
    local nearest = 1000
    for _ = 1, 700 do
        nearest = math.min(nearest, away(tank, first))
        if away(tank, second) < 3 then break end
        WaitTicks(1)
    end
    gate.row(nearest < 3 and away(tank, second) < 3,
        string.format('it went by the first (%.1f) to the second (%.1f)', nearest, away(tank, second)))

    -- Given while the next one is being built.
    IssueBuildFactory({ hall }, 'uel0201', 1)
    WaitTicks(20)
    IssueClearFactoryCommands({ hall })
    local third = spot(20, 60)
    IssueFactoryRallyPoint({ hall }, third)
    local other = product()
    gate.row(other ~= nil, 'a second one is built')
    WaitTicks(2)
    queue = other and other:GetCommandQueue() or {}
    n = table.getn(queue)
    gate.row(n >= 1 and math.abs(queue[n].z - third[3]) < 0.01 and (n < 2 or math.abs(queue[n - 1].x - first[1]) > 1),
        'and gets the new list only: ' .. n)
    for _ = 1, 700 do
        if away(other, third) < 3 then break end
        WaitTicks(1)
    end
    gate.row(away(other, third) < 3, 'which it carries out: ' .. away(other, third))
    gate.done()
end)
