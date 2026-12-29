-- What cannot move takes the ogrids it stands on from the tick it is created to the tick it is
-- gone, whoever created it and however it ends, and nothing else is ever taken. So do rocks.
-- The expected map is worked out here, every time, from the units that stand in the square and
-- their blueprints. gate.taken is the engine's.
gate.want = 18
gate.ticks = 12000

local SIDE = 44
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
            if good and table.getn(GetUnitsInRect(Rect(x - 5, z - 5, x + size + 5, z + size + 5)) or {}) == 0 then return x, z end
        end
    end
    error('no site')
end
local function round(v) -- to the nearest, halves to the even one
    local low = math.floor(v)
    if v - low < 0.5 or (v - low == 0.5 and math.mod(low, 2) == 0) then return low end
    return low + 1
end
local function stands_still(bp)
    local motion = bp.Physics.MotionType
    return (bp.Physics.MaxSpeed or 0) == 0 or motion == nil or motion == 'RULEUMT_None'
end

-- Ogrids of the square at (x0, z0) where the engine's map differs from what the
-- units there take, and how many they take.
local function compare(x0, z0)
    local want = {}
    for _, unit in GetUnitsInRect(Rect(x0, z0, x0 + SIDE, z0 + SIDE)) or {} do
        local bp = unit:GetBlueprint()
        if stands_still(bp) then
            local caps = bp.Physics.BuildOnLayerCaps or { LAYER_Land = true }
            local ground = caps.LAYER_Land or caps.LAYER_Seabed or caps.LAYER_Sub
            local p = unit:GetPosition()
            local rects = {}
            if bp.Physics.OccupyRects then
                local r = bp.Physics.OccupyRects
                for i = 1, table.getn(r), 4 do
                    local cx, cz, hx, hz = p[1] + r[i], p[3] + r[i + 1], r[i + 2], r[i + 3]
                    table.insert(rects, { math.floor(cx - hx + 0.5), math.floor(cz - hz + 0.5), math.floor(cx + hx + 0.5), math.floor(cz + hz + 0.5) })
                end
            else
                local w, d = bp.Footprint.SizeX, bp.Footprint.SizeZ
                local x, z = round(p[1] - w / 2), round(p[3] - d / 2)
                table.insert(rects, { x, z, x + w, z + d })
            end
            for _, r in rects do
                for z = r[2], r[4] - 1 do
                    for x = r[1], r[3] - 1 do
                        local key = z * 4096 + x
                        want[key] = want[key] or { false, false }
                        if ground then want[key][1] = true end
                        if caps.LAYER_Water then want[key][2] = true end
                    end
                end
            end
        end
    end
    local wrong, taken = 0, 0
    for z = z0, z0 + SIDE - 1 do
        for x = x0, x0 + SIDE - 1 do
            local ground, water = gate.taken(x, z)
            local w = want[z * 4096 + x] or { false, false }
            if ground ~= w[1] or water ~= w[2] then wrong = wrong + 1 end
            if w[1] or w[2] then taken = taken + 1 end
        end
    end
    return wrong, taken
end

local X, Z
-- Waits for `done`, comparing on every fifth tick. Returns the worst difference.
local function through(done, limit)
    local worst, t = 0, 0
    while t < limit and not done() do
        if math.mod(t, 5) == 0 then worst = math.max(worst, (compare(X, Z))) end
        WaitTicks(1)
        t = t + 1
    end
    WaitTicks(2)
    return math.max(worst, (compare(X, Z))), t < limit
end
local function row(text, worst, happened, least)
    local _, taken = compare(X, Z)
    gate.row(worst == 0 and happened and taken >= least, text .. ': ' .. worst .. ' ogrids wrong, ' .. taken .. ' taken' .. (happened and '' or ', DID NOT HAPPEN'))
end
local function place(bp, x, z, army) return CreateUnitHPR(bp, army or 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0) end
local function gone(unit) return function() return unit:BeenDestroyed() end end

ForkThread(function()
    WaitTicks(1)
    X, Z = site(SIDE)
    for _, prop in GetReclaimablesInRect(Rect(X - 5, Z - 5, X + SIDE + 5, Z + SIDE + 5)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    local brain = GetArmyBrain('ARMY_1')
    brain:GiveStorage('MASS', 1e6)
    brain:GiveStorage('ENERGY', 1e7)
    ForkThread(function()
        while true do
            brain:GiveResource('MASS', 1e5) brain:GiveResource('ENERGY', 1e6)
            WaitTicks(10)
        end
    end)
    WaitTicks(60)

    local wrong, taken = compare(X, Z)
    gate.row(wrong == 0 and taken == 0, 'nobody there: ' .. wrong .. ' wrong')
    for i = 0, 5 do place('uel0201', X + 4.5 + 2 * i, Z + 40.5) end
    WaitTicks(20)
    wrong, taken = compare(X, Z)
    gate.row(wrong == 0 and taken == 0, 'parked tanks take nothing: ' .. wrong .. ' wrong')

    local script = place('ueb0101', X + 8.5, Z + 8.5)
    row('a factory a script made', (compare(X, Z)), true, 25)

    -- Built: solid from the moment the site exists.
    local mason = place('uel0001', X + 24.5, Z + 24.5)
    mason:SetBuildRate(60)
    IssueBuildMobile({ mason }, { X + 24.5, 0, Z + 14.5 }, 'ueb0101', {})
    local worst, happened = through(function() return mason.UnitBeingBuilt end, 600)
    local half = mason.UnitBeingBuilt
    row('a site at its first tick', worst, happened and half:GetFractionComplete() < 1, 50)
    IssueClearCommands({ mason })
    WaitTicks(5)
    row('left unfinished', (compare(X, Z)), not half:BeenDestroyed(), 50)
    half:Destroy()
    worst, happened = through(gone(half), 50)
    row('cancelled', worst, happened, 25)
    IssueBuildMobile({ mason }, { X + 24.5, 0, Z + 14.5 }, 'ueb0101', {})
    local hall
    worst, happened = through(function()
        hall = mason.UnitBeingBuilt or hall
        return hall and hall:GetFractionComplete() == 1
    end, 900)
    row('finished', worst, happened, 50)

    -- Upgraded: the new one stands where the old one does.
    hall:SetBuildRate(60)
    IssueUpgrade({ hall }, 'ueb0201')
    worst, happened = through(function() return hall.UnitBeingBuilt end, 200)
    row('an upgrade begun', worst, happened, 50)
    IssueClearCommands({ hall })
    local next_one = hall.UnitBeingBuilt
    if next_one and not next_one:BeenDestroyed() then next_one:Destroy() end
    worst, happened = through(function() return not next_one or next_one:BeenDestroyed() end, 50)
    row('an upgrade given up', worst, happened and not hall:BeenDestroyed(), 50)
    IssueUpgrade({ hall }, 'ueb0201')
    worst, happened = through(gone(hall), 3000)
    row('an upgrade finished', worst, happened, 50)

    -- To another army and back.
    ChangeUnitArmy(script, 2)
    worst = through(function() return false end, 10)
    row('given away', worst, script:BeenDestroyed(), 50)
    local given = (GetUnitsInRect(Rect(X + 5, Z + 5, X + 12, Z + 12)) or {})[1]
    local thief = place('uel0105', X + 8.5, Z + 14.5)
    thief:SetBuildRate(500)
    IssueCapture({ thief }, given)
    worst, happened = through(gone(given), 1500)
    row('captured', worst, happened, 50)

    -- Neighbours that touch, and overlap: the one that goes takes nothing along.
    local wall = {}
    for i = 0, 6 do table.insert(wall, place('ueb5101', X + 5.5 + i, Z + 30.5)) end
    local beside = place('ueb1101', X + 8.5, Z + 32.5)
    local across = place('ueb0101', X + 9.5, Z + 29.5)
    row('neighbours', (compare(X, Z)), true, 57)
    across:Kill()
    worst, happened = through(gone(across), 400)
    row('one of them killed', worst, happened, 57)
    wall[3]:Destroy() beside:Destroy()
    worst, happened = through(gone(beside), 50)
    row('two more removed', worst, happened, 56)

    -- One that lists its own rectangles.
    local gate_way = place('ueb0304', X + 34.5, Z + 34.5)
    row('a gateway', (compare(X, Z)), gate_way:GetBlueprint().Physics.OccupyRects ~= nil, 57)

    -- Every kind of prop the game has, one after another on the same spot.
    local x, z = site(SIDE)
    local kinds, solid, wrong, left, worst_kind = 0, 0, 0, 0, ''
    for id, bp in __blueprints do
        if type(id) == 'string' and string.find(id, '_prop%.bp$') and bp.Economy then
            local foot = bp.Footprint or {}
            local caps = foot.OccupancyCaps or 0
            local worth = (bp.Economy.ReclaimMassMax or 0) > 0 or (bp.Economy.ReclaimEnergyMax or 0) > 0
            local w = foot.SizeX and foot.SizeX > 0 and foot.SizeX or math.max(1, math.ceil(bp.SizeX or 1))
            local d = foot.SizeZ and foot.SizeZ > 0 and foot.SizeZ or math.max(1, math.ceil(bp.SizeZ or 1))
            local land = worth and (math.mod(caps, 8) > 0)
            if w < 20 and d < 20 then
                local prop = CreateProp({ x + 20 + w / 2, GetSurfaceHeight(x + 20, z + 20), z + 20 + d / 2 }, id)
                local bad = 0
                for dz = -1, d do
                    for dx = -1, w do
                        local inside = dx >= 0 and dz >= 0 and dx < w and dz < d
                        if (gate.taken(x + 20 + dx, z + 20 + dz) == true) ~= (land and inside) then bad = bad + 1 end
                    end
                end
                prop:Destroy()
                WaitTicks(1) -- it holds its ground until it goes (Moho 0x102d46b0)
                for dz = 0, d - 1 do for dx = 0, w - 1 do if gate.taken(x + 20 + dx, z + 20 + dz) then left = left + 1 end end end
                kinds = kinds + 1
                if land then solid = solid + 1 end
                if bad > 0 then wrong = wrong + 1 worst_kind = id end
            end
        end
    end
    gate.row(kinds > 100 and solid > 10 and wrong == 0 and left == 0,
        kinds .. ' kinds of props, ' .. solid .. ' that take ground; ' .. wrong .. ' take it wrongly, ' .. left .. ' ogrids left taken ' .. worst_kind)
    -- And a unit goes round one.
    local rock
    for id, bp in __blueprints do
        if type(id) == 'string' and string.find(id, '_prop%.bp$') and bp.Economy and (bp.Economy.ReclaimMassMax or 0) > 0
            and math.mod((bp.Footprint or {}).OccupancyCaps or 0, 2) == 1 and (bp.SizeX or 0) > 2 and (bp.SizeX or 0) < 12
            and (not rock or id < rock) then rock = id end
    end
    local stone = CreateProp({ x + 20.5, GetSurfaceHeight(x + 20.5, z + 20.5), z + 20.5 }, rock)
    local tank = place('uel0201', x + 20.5, z + 5.5)
    WaitTicks(2)
    IssueMove({ tank }, { x + 20.5, GetSurfaceHeight(x + 20.5, z + 38.5), z + 38.5 })
    local on, ticks = 0, 0
    repeat
        WaitTicks(1)
        ticks = ticks + 1
        local p = tank:GetPosition()
        if gate.taken(math.floor(p[1]), math.floor(p[3])) then on = on + 1 end
    until table.getn(tank:GetCommandQueue()) == 0 or ticks > 600
    local p = tank:GetPosition()
    gate.row(on == 0 and VDist2(p[1], p[3], x + 20.5, z + 38.5) < 1, 'a tank goes round ' .. rock .. ': ' .. on .. ' ticks on it')
    stone:Destroy()
    gate.done()
end)
