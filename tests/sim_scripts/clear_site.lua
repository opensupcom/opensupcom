-- Nothing is begun on top of anybody. Those of the builder's army who stand on the site walk
-- off without an order, and the builder looks again every five seconds. When the site does not
-- get free the order fails.
gate.want = 7
gate.ticks = 3000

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
    local x, z = site(60)
    WaitTicks(60)
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    -- The furthest a unit's middle is from the middle of the site, along one side.
    local function off(unit, at)
        local p = unit:GetPosition()
        return math.max(math.abs(p[1] - at[1]), math.abs(p[3] - at[3]))
    end
    local brain = ArmyBrains[1]
    local hall = __blueprints.ueb0101
    local half = hall.Footprint.SizeX / 2

    local at = spot(20.5, 20.5)
    local builder = place('uel0105', 'ARMY_1', 12.5, 20.5)
    local tanks = { place('uel0201', 'ARMY_1', 20.5, 20.5), place('uel0201', 'ARMY_1', 19.5, 19.5), place('uel0201', 'ARMY_1', 22.5, 21.5) }
    WaitTicks(30)
    local there = 0
    for _, tank in tanks do if off(tank, at) < half then there = there + 1 end end
    IssueBuildMobile({ builder }, at, 'ueb0101', {})
    local begun, ordered = nil, 0
    for tick = 1, 600 do
        WaitTicks(1)
        for _, tank in tanks do ordered = math.max(ordered, table.getn(tank:GetCommandQueue())) end
        if brain:GetListOfUnits(categories.ueb0101, false)[1] then begun = tick break end
    end
    local nearest = 1e9
    for _, tank in tanks do nearest = math.min(nearest, off(tank, at)) end
    gate.row(there == 3 and begun, there .. ' tanks stood on the site, the factory is begun after ' .. tostring(begun) .. ' ticks')
    gate.row(nearest > half, 'when it is begun nobody is on it any more: the nearest is ' .. nearest .. ' from its middle, half of it is ' .. half)
    gate.row(begun and begun > 50, 'and that takes the builder at least one second look')
    gate.row(ordered == 0, 'they were given no order')
    WaitTicks(60)
    local rest = 0
    for _, tank in tanks do if not tank:IsMoving() and tank:IsIdleState() then rest = rest + 1 end end
    gate.row(rest == 3, rest .. ' of them stand still again')
    IssueClearCommands({ builder })

    -- Somebody else's does not go.
    at = spot(40.5, 40.5)
    local other = place('uel0105', 'ARMY_2', 40.5, 40.5)
    local second = place('uel0105', 'ARMY_1', 32.5, 40.5)
    WaitTicks(30)
    IssueBuildMobile({ second }, at, 'ueb1101', {})
    local over
    for tick = 1, 900 do
        WaitTicks(1)
        if table.getn(second:GetCommandQueue()) == 0 then over = tick break end
    end
    gate.row(off(other, at) < 0.5 and table.getn(brain:GetListOfUnits(categories.ueb1101, false)) == 0,
        'another army\'s engineer stays, ' .. off(other, at) .. ' from the middle, and nothing is built over it')
    gate.row(over and over > 500, 'after eleven looks the order is over: ' .. tostring(over) .. ' ticks')
    gate.done()
end)
