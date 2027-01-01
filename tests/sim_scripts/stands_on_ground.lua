-- A building stands on the ground that its script has levelled under it, and lies along the slope
-- that is left there: the original levels to one height, FAF evenly between the corners of the
-- skirt, and then it turns the building by what the ground rises from the building's own height
-- (TerrainUtils.lua). FlattenMapRect puts a building on the new ground at once (exe 0x00752723).
-- One relation holds for both games: the height is the ground's, and up is the ground's normal.
-- What its script does not level, as the original's on the sea bed, stands upright on its middle.
gate.want = 12
gate.ticks = 12000

local STEP = 1 / 128 -- of the heights of a map

local function up_of(entity) -- its own up, in the world
    local q = entity:GetOrientation()
    local x, y, z, w = q[1], q[2], q[3], q[4]
    return 2 * (x * y - w * z), 1 - 2 * (x * x + z * z), 2 * (y * z + w * x)
end

-- How far it is over the ground, and how many degrees it leans from the ground's normal; the
-- normal is taken across its footprint. The third is what rounded heights can do to that angle.
local function stance(unit, upright)
    local bp, p = unit:GetBlueprint(), unit:GetPosition()
    local hx, hz = bp.Footprint.SizeX / 2, bp.Footprint.SizeZ / 2
    local gx = (GetTerrainHeight(p[1] + hx, p[3]) - GetTerrainHeight(p[1] - hx, p[3])) / (2 * hx)
    local gz = (GetTerrainHeight(p[1], p[3] + hz) - GetTerrainHeight(p[1], p[3] - hz)) / (2 * hz)
    if upright or bp.Physics.StandUpright or bp.Physics.AltitudeToTerrain then gx, gz = 0, 0 end
    local ux, uy, uz = up_of(unit)
    local cos = (uy - ux * gx - uz * gz) / math.sqrt(1 + gx * gx + gz * gz)
    return p[2] - GetTerrainHeight(p[1], p[3]), math.deg(math.acos(math.min(1, cos))),
        math.deg(math.atan(3 * STEP / math.min(hx, hz)))
end
local function row(unit, what)
    if not unit or unit:BeenDestroyed() then return gate.row(false, what .. ': there is none') end
    local over, leans, most = stance(unit)
    local _, uy = up_of(unit)
    gate.row(math.abs(over) < STEP and leans < most, what .. ' (' .. unit:GetUnitId() .. ', ' .. unit:GetCurrentLayer()
        .. ') is ' .. over .. ' over the ground and ' .. leans .. ' degrees off its slope; from upright '
        .. math.deg(math.acos(math.min(1, uy))))
end

local function site(size, wet, from)
    for z = from, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local depth = GetSurfaceHeight(x + dx, z + dz) - GetTerrainHeight(x + dx, z + dz)
                    if wet then good = depth >= 5 else good = depth == 0 end
                    if not good then break end
                end
                if not good then break end
            end
            if good and table.getn(GetUnitsInRect(Rect(x - 5, z - 5, x + size + 5, z + size + 5)) or {}) == 0 then return x, z end
        end
    end
    error('no site')
end

-- A slope with a hump of `hump` in the middle, which is what a building levels.
local function uneven(x, z, half, height, hump)
    for i = -half, half do
        for j = -half, half do
            local h = height + 0.06 * i - 0.04 * j
            if math.abs(i) < 2 and math.abs(j) < 2 then h = h + hump end
            FlattenMapRect(x + i, z + j, 0, 0, h)
        end
    end
end
local function heights(x, z, half)
    local all = {}
    for i = -half, half do
        for j = -half, half do table.insert(all, GetTerrainHeight(x + i, z + j)) end
    end
    return table.concat(all, ' ')
end
local function middle(bp, x, z) -- the middle of a footprint that covers whole ogrids
    return x + math.mod(bp.Footprint.SizeX, 2) / 2, z + math.mod(bp.Footprint.SizeZ, 2) / 2
end
local function make(id, x, z)
    x, z = middle(__blueprints[id], x, z)
    return CreateUnitHPR(id, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    brain:GiveStorage('Mass', 1000000)
    brain:GiveStorage('Energy', 10000000)

    -- Everything that levels the ground under itself, made by a script.
    local ids = {}
    for id, bp in __blueprints do
        if type(id) == 'string' and string.len(id) == 7 and bp.Physics and bp.Physics.FlattenSkirt and bp.Footprint
            and bp.Physics.MotionType == 'RULEUMT_None' then table.insert(ids, id) end
    end
    table.sort(ids)
    local function all_of(layer, wet)
        local x, z = site(48, wet, 40)
        local mid_x, mid_z, height = x + 24, z + 24, GetTerrainHeight(x + 24, z + 24)
        local count, levelled, wrong, off, worst = 0, 0, 0, 0, ''
        for _, id in ids do
            local bp = __blueprints[id]
            if (bp.Physics.BuildOnLayerCaps or { LAYER_Land = not wet })[layer] then
                local half = math.min(23, math.ceil(math.max(bp.Physics.SkirtSizeX or 1, bp.Physics.SkirtSizeZ or 1) / 2) + 3)
                uneven(mid_x, mid_z, half, height, 0.4)
                local before = heights(mid_x, mid_z, half)
                local unit = make(id, mid_x, mid_z)
                local same = heights(mid_x, mid_z, half) == before
                local over, leans, most = stance(unit)
                if same and leans > most then over, leans = stance(unit, true) end
                count, levelled = count + 1, levelled + (same and 0 or 1)
                if math.abs(over) >= STEP or leans >= most then
                    wrong = wrong + 1
                    if leans >= off then worst, off = ', the worst ' .. id .. ', ' .. over .. ' over it and ' .. leans .. ' degrees off', leans end
                end
                unit:Destroy()
                WaitTicks(2)
            end
        end
        gate.row(count > 0 and (levelled > 0 or wet) and wrong == 0, wrong .. ' of ' .. count .. ' buildings on ' .. layer .. ', '
            .. levelled .. ' of which have levelled it, are off the ground or its slope' .. worst)
    end
    all_of('LAYER_Land', false)
    all_of('LAYER_Seabed', true)

    -- An engineer builds them, on uneven ground.
    local x, z = site(64, false, 120)
    local base = GetTerrainHeight(x + 32, z + 32)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 69, z + 69)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    for i = 0, 64 do
        for j = 0, 64 do FlattenMapRect(x + i, z + j, 0, 0, base + 0.06 * (i - 32) - 0.04 * (j - 32)) end
    end
    local function wait_for(builder)
        local built
        for _ = 1, 1500 do
            built = built or builder.UnitBeingBuilt
            if built and (built:BeenDestroyed() or built:GetFractionComplete() == 1) then break end
            brain:GiveResource('Mass', 1000000)
            brain:GiveResource('Energy', 10000000)
            WaitTicks(1)
        end
        WaitTicks(2)
        return built
    end
    local function begin(id, dx, dz)
        local bx, bz = middle(__blueprints[id], x + dx, z + dz)
        uneven(x + dx, z + dz, 1, GetTerrainHeight(x + dx, z + dz), 0.09)
        local engineer = CreateUnitHPR('uel0309', 'ARMY_1', bx + 9, GetTerrainHeight(bx + 9, bz), bz, 0, 0, 0)
        WaitTicks(3)
        IssueBuildMobile({ engineer }, { bx, GetSurfaceHeight(bx, bz), bz }, id, {})
        return engineer
    end
    local function build(id, dx, dz)
        local engineer = begin(id, dx, dz)
        engineer:SetBuildRate(3000)
        local built = wait_for(engineer)
        engineer:Destroy()
        return built
    end
    row(build('ueb2303', 10, 10), 'artillery that an engineer has built')
    row(build('ueb2301', 10, 24), 'a tower that an engineer has built')
    row(build('ueb0101', 40, 12), 'a factory that an engineer has built')

    -- What it becomes is made at its place.
    local radar = build('ueb3101', 10, 40)
    if radar then IssueUpgrade({ radar }, 'ueb3201') end
    row(radar and wait_for(radar), 'an upgraded radar')

    -- The ground under them changes afterwards, as when a neighbour levels its own.
    local done, builder = make('ueb1101', x + 38, z + 40), begin('ueb1101', 48, 40)
    for _ = 1, 100 do
        if builder.UnitBeingBuilt then break end
        WaitTicks(1)
    end
    local begun = builder.UnitBeingBuilt
    for name, unit in { ['finished'] = done, ['begun'] = begun } do
        local px, before, pz = unpack(unit:GetPosition())
        local ax, ay, az = up_of(unit)
        local level = GetTerrainHeight(px, pz) + 2
        FlattenMapRect(math.floor(px) - 3, math.floor(pz) - 3, 6, 6, level)
        local after = unit:GetPosition()[2]
        local bx, by, bz = up_of(unit)
        gate.row(after == GetTerrainHeight(px, pz) and after - before > 1.9 and unit:GetFractionComplete() < 1 == (name == 'begun'),
            'the ground rises by ' .. GetTerrainHeight(px, pz) - before .. ', the ' .. name .. ' building on it by ' .. after - before .. ' in the same tick')
        gate.row(ax == bx and ay == by and az == bz, 'and it keeps its angle')
    end

    -- What is left of it lies where it stood.
    local at = { unpack(done:GetPosition()) }
    local wreck = done:CreateWreckageProp(0)
    done:Destroy()
    WaitTicks(2)
    local lies = wreck:GetPosition()
    gate.row(math.abs(lies[2] - at[2]) < STEP and math.abs(lies[2] - GetTerrainHeight(lies[1], lies[3])) < STEP,
        'its wreck is ' .. lies[2] - GetTerrainHeight(lies[1], lies[3]) .. ' over the ground')

    -- On the water the ground is levelled as well, far below, and the building stays afloat.
    local wx, wz = site(48, true, 40)
    uneven(wx + 24, wz + 24, 6, GetTerrainHeight(wx + 24, wz + 24), 0.4)
    local launcher = make('ueb2205', wx + 24, wz + 24)
    local p, _, lies_level = launcher:GetPosition(), up_of(launcher)
    gate.row(launcher:GetCurrentLayer() == 'Water' and p[2] == GetSurfaceHeight(p[1], p[3]) and lies_level == 1,
        'a torpedo launcher is on ' .. launcher:GetCurrentLayer() .. ', ' .. p[2] - GetSurfaceHeight(p[1], p[3]) .. ' over it')
    gate.done()
end)
