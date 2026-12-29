-- A body's height comes from its layer, whatever moved it. A submarine lies at the depth its
-- blueprint states while it moves, rests and is run into; a walker on the seabed stays on it.
-- Dive and surface take retail's time (exe 0x006c9ca0) and change the layer at the end.
gate.want = 14
gate.ticks = 6000

local WATER

-- A square of open water at least `deep` deep.
local function site(size, deep)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    good = GetSurfaceHeight(x + dx, z + dz) - GetTerrainHeight(x + dx, z + dz) >= deep
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end

local function place(bp, x, z)
    return CreateUnitHPR(bp, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end

local function y(unit) return unit:GetPosition()[2] end

-- The farthest any of the units was from where `height(unit)` puts it.
local function watch(units, ticks, height)
    local worst = 0
    for _ = 1, ticks do
        WaitTicks(1)
        for _, u in units do worst = math.max(worst, math.abs(y(u) - height(u))) end
    end
    return worst
end

-- How long the way takes, by the rule itself.
local function ticks_between(from, to)
    local n, at = 0, from
    local bottom = math.min(from, to)
    while at ~= to do
        local way = math.abs(at / bottom)
        if way > 0.5 then way = 1 - way end
        local step = math.max(0.01, 0.1 * math.sin(math.pi * way))
        at = to > from and math.min(at + step, to) or math.max(at - step, to)
        n = n + 1
    end
    return n
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(100, 6)
    WATER = GetSurfaceHeight(x + 40, z + 40)
    local sub = place('ues0304', x + 20, z + 20)
    local depth = sub:GetBlueprint().Physics.Elevation
    local function deep(u) return WATER + u:GetBlueprint().Physics.Elevation end
    gate.row(depth < 0 and sub:GetCurrentLayer() == 'Sub' and math.abs(y(sub) - deep(sub)) < 0.01,
        'a new submarine is on ' .. sub:GetCurrentLayer() .. ', ' .. (WATER - y(sub)) .. ' down; its blueprint says ' .. -depth)
    local big = place('ues0401', x + 80, z + 80)
    gate.row(big:GetCurrentLayer() == 'Water', 'an experimental one begins on ' .. big:GetCurrentLayer())
    big:Destroy()

    IssueMove({ sub }, { x + 60, WATER, z + 20 })
    local worst = watch({ sub }, 40, deep)
    local gone = VDist2(x + 20, z + 20, sub:GetPosition()[1], sub:GetPosition()[3])
    gate.row(gone > 3 and worst < 0.01, 'it moved ' .. gone .. ' and was never more than ' .. worst .. ' off its depth')
    IssueClearCommands({ sub })
    worst = watch({ sub }, 100, deep)
    gate.row(worst < 0.01, 'at rest: ' .. worst .. ' off')

    -- Pushed: one is told to go where the other lies.
    local function push(bp, dx, dz, height)
        local a, b = place(bp, x + dx, z + dz), place(bp, x + dx + 0.4, z + dz)
        IssueMove({ b }, { x + dx - 15, WATER, z + dz })
        local off = watch({ a, b }, 60, height)
        local p = a:GetPosition()
        local pushed = VDist2(x + dx, z + dz, p[1], p[3])
        return a, b, off, pushed
    end
    local a, b, pushed
    a, b, worst, pushed = push('ues0203', 20, 60, deep)
    -- Nothing under water pushes (exe 0x006bfb15).
    gate.row(pushed < 0.01 and worst < 0.01, 'one that another sails into moved ' .. pushed .. '; never more than ' .. worst .. ' off their depth')
    a:Destroy()
    b:Destroy()

    -- A walker on the seabed: no lower and no higher than the ground under it. Where
    -- between, slopes.lua asks.
    local function floor(u)
        local p, bp = u:GetPosition(), u:GetBlueprint()
        local r = VDist2(0, 0, bp.SizeX, bp.SizeZ) / 2
        local low = GetTerrainHeight(p[1], p[3])
        local high = low
        for dx = -r, r, r / 2 do
            for dz = -r, r, r / 2 do
                local g = GetTerrainHeight(p[1] + dx, p[3] + dz)
                low, high = math.min(low, g), math.max(high, g)
            end
        end
        return math.max(low, math.min(high, p[2]))
    end
    a, b, worst, pushed = push('uel0001', 60, 60, floor)
    gate.row(a:GetCurrentLayer() == 'Seabed' and WATER - y(a) > 5,
        'a commander put in the sea stands on ' .. a:GetCurrentLayer() .. ', ' .. (WATER - y(a)) .. ' down')
    gate.row(pushed > 0.05 and worst < 0.01, 'one pushed ' .. pushed .. ' by another; never more than ' .. worst .. ' off the seabed')
    a:Destroy()
    b:Destroy()

    -- Up, with a move queued behind it: the order itself takes no time.
    local events = {}
    local heard = sub.OnMotionVertEventChange
    sub.OnMotionVertEventChange = function(self, new, old)
        table.insert(events, new .. '<' .. old)
        return heard(self, new, old)
    end
    local function change(layer)
        local from = table.copy(sub:GetPosition())
        local n, sudden, last = 0, 0, y(sub)
        IssueDive({ sub })
        IssueMove({ sub }, { from[1] > x + 50 and x + 20 or x + 80, WATER, z + 20 })
        while sub:GetCurrentLayer() ~= layer and n < 400 do
            WaitTicks(1)
            n = n + 1
            sudden = math.max(sudden, math.abs(y(sub) - last))
            last = y(sub)
        end
        local moved = VDist2(from[1], from[3], sub:GetPosition()[1], sub:GetPosition()[3])
        IssueClearCommands({ sub })
        return n, sudden, moved
    end
    local n, sudden, moved = change('Water')
    local want = ticks_between(depth, 0)
    gate.row(math.abs(n - want) <= 2, 'coming up took ' .. n .. ' ticks, the rule says ' .. want)
    gate.row(sudden <= 0.1001 and math.abs(y(sub) - WATER) < 0.01, 'at most ' .. sudden .. ' a tick, and it lies ' .. (WATER - y(sub)) .. ' down')
    gate.row(moved > 2, 'it moved ' .. moved .. ' on the way up')
    WaitTicks(30)
    n, sudden = change('Sub')
    want = ticks_between(0, depth)
    gate.row(math.abs(n - want) <= 2, 'going down took ' .. n .. ' ticks, the rule says ' .. want)
    gate.row(sudden <= 0.1001 and math.abs(y(sub) - deep(sub)) < 0.01, 'at most ' .. sudden .. ' a tick, and it lies ' .. (WATER - y(sub)) .. ' down')
    local said = table.concat(events, ' ')
    gate.row(said == 'Up<Bottom Top<Up Down<Top Bottom<Down', 'the script heard ' .. said)

    -- Out of a factory.
    local yard = place('ueb0103', x + 50, z + 50)
    local brain = yard:GetAIBrain()
    brain:GiveStorage('MASS', 100000)
    brain:GiveStorage('ENERGY', 100000)
    IssueBuildFactory({ yard }, 'ues0203', 1)
    local product
    for _ = 1, 2500 do
        brain:GiveResource('MASS', 1000)
        brain:GiveResource('ENERGY', 10000)
        WaitTicks(1)
        product = product or yard.UnitBeingBuilt
        if product and not product:IsBeingBuilt() and not product:IsUnitState('Attached')
            and VDist2(x + 50, z + 50, product:GetPosition()[1], product:GetPosition()[3]) > 12 then break end
    end
    gate.row(product and product:GetCurrentLayer() == 'Sub' and math.abs(y(product) - deep(product)) < 0.01,
        'one from a factory is on ' .. (product and product:GetCurrentLayer() .. ', ' .. (WATER - y(product)) .. ' down' or 'nothing'))
    gate.done()
end)
