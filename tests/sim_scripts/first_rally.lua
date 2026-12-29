-- A new factory has a rally point before anybody sets one, where its blueprint says, and what
-- it makes goes there and leaves its door free. A factory keeps its rally point when it is
-- upgraded.
gate.want = 7
gate.ticks = 4000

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
    local x, z = site(60)
    WaitTicks(60)
    local function place(bp, dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function first(factory)
        local e, p = factory:GetBlueprint().Economy, factory:GetPosition()
        return { p[1] + (e.InitialRallyX or 0), p[2], p[3] + (e.InitialRallyZ or 5) }
    end
    local function far(a, b) return VDist2(a[1], a[3], b[1], b[3]) end
    local function has(factory, name)
        local p, want = factory:GetRallyPoint(), first(factory)
        gate.row(far(p, want) < 0.01, name .. ': rally point ' .. far(p, factory:GetPosition()) .. ' from it, '
            .. far(p, want) .. ' from where the blueprint has it')
    end
    local hall = place('ueb0101', 20.5, 20.5)
    has(hall, 'a land factory')
    has(place('ueb0103', 45, 45), 'a naval factory')

    -- Three tanks, and nobody ever sets a rally point.
    hall:SetBuildRate(300)
    IssueBuildFactory({ hall }, 'uel0201', 3)
    local brain = ArmyBrains[1]
    local tanks, last = {}, nil
    for tick = 1, 1500 do
        tanks = brain:GetListOfUnits(categories.uel0201, false)
        local rest = table.getn(tanks) == 3 and hall:IsIdleState()
        for _, tank in tanks do rest = rest and tank:GetFractionComplete() == 1 and tank:IsIdleState() end
        if rest then last = tick break end
        WaitTicks(1)
    end
    local nearest, furthest = 1e9, 0
    for _, tank in tanks do
        local d = far(tank:GetPosition(), first(hall))
        nearest, furthest = math.min(nearest, d), math.max(furthest, d)
    end
    gate.row(last, 'three tanks are made and stand still after ' .. tostring(last) .. ' ticks')
    gate.row(nearest < 1.5 and furthest < 5, 'round the rally point: from ' .. nearest .. ' to ' .. furthest .. ' away')

    -- Set by hand, then upgraded.
    local mine = { x + 40, GetSurfaceHeight(x + 40, z + 20), z + 20 }
    IssueClearFactoryCommands({ hall }) -- a rally point is added to the others
    IssueFactoryRallyPoint({ hall }, mine)
    IssueUpgrade({ hall }, 'ueb0201')
    local better
    for _ = 1, 1500 do
        better = brain:GetListOfUnits(categories.ueb0201, false)[1]
        if better and better:GetFractionComplete() == 1 and hall:BeenDestroyed() then break end
        brain:GiveResource('MASS', 1000)
        brain:GiveResource('ENERGY', 10000)
        WaitTicks(1)
    end
    gate.row(better and hall:BeenDestroyed(), 'it is upgraded')
    gate.row(better and far(better:GetRallyPoint(), mine) < 0.01, 'and still sends them where the old one did')
    gate.row(better and far(better:GetPosition(), first(better)) > 1, 'which is not where a new one would')
    gate.done()
end)
