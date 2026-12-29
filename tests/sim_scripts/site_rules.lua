-- Where a building may stand. The skirts of two buildings may touch and not overlap, whoever
-- owns the other and however far it is built; ground too uneven or too wet is refused, and so
-- is a deposit under the skirt. The expected answers are worked out here from the blueprints
-- and the map.
-- IssueBuildMobile does not ask. The order is taken as it is given, to a place that cannot be
-- built on as well (exe 0x006fc5e0 looks for the nearest builder, never for another place), and
-- ends when the builder gets there.
gate.want = 11
gate.ticks = 4000

local brain
local function skirt(id, x, z)
    local bp = GetUnitBlueprintByName and GetUnitBlueprintByName(id) or __blueprints[id]
    local f, p = bp.Footprint or {}, bp.Physics
    local fx, fz = f.SizeX or math.ceil(bp.SizeX), f.SizeZ or math.ceil(bp.SizeZ)
    local x0 = math.floor(x - fx / 2 + 0.5) + (p.SkirtOffsetX or 0)
    local z0 = math.floor(z - fz / 2 + 0.5) + (p.SkirtOffsetZ or 0)
    return x0, z0, x0 + p.SkirtSizeX, z0 + p.SkirtSizeZ
end
local function clash(a, ax, az, b, bx, bz)
    local x0, z0, x1, z1 = skirt(a, ax, az)
    local u0, v0, u1, v1 = skirt(b, bx, bz)
    return x0 < u1 and u0 < x1 and z0 < v1 and v0 < z1
end
-- Level open ground, `size` each way.
local function site(size)
    for z = 48, 976 - size, 8 do
        for x = 48, 976 - size, 8 do
            local good, first = true, GetTerrainHeight(x, z)
            for dz = 0, size, 2 do
                for dx = 0, size, 2 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - first) < 0.4
                    if not good then break end
                end
                if not good then break end
            end
            if good and table.getn(GetUnitsInRect(Rect(x - 20, z - 20, x + size + 20, z + size + 20)) or {}) == 0 then
                for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + size + 5, z + size + 5)) or {} do
                    if IsProp(prop) then prop:Destroy() end
                end
                return x, z
            end
        end
    end
    error('no site')
end
local function place(bp, army, x, z)
    return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end
local function may(bp, x, z) return brain:CanBuildStructureAt(bp, { x, GetSurfaceHeight(x, z), z }) and true or false end
-- A small building at every distance from a factory: agreed, refused, allowed.
local function around(fx, fz)
    local wrong, no, yes = 0, 0, 0
    for dz = 0, 9 do
        for dx = 0, 9 do
            local x, z = fx + dx, fz + dz
            local open = not clash('ueb1101', x, z, 'ueb0101', fx, fz)
            if open then yes = yes + 1 else no = no + 1 end
            if may('ueb1101', x, z) ~= open then wrong = wrong + 1 end
        end
    end
    return wrong, no, yes
end

ForkThread(function()
    WaitTicks(1)
    brain = ArmyBrains[1]
    brain:GiveStorage('Mass', 100000)
    brain:GiveStorage('Energy', 1000000)
    brain:GiveResource('Mass', 100000)
    brain:GiveResource('Energy', 1000000)
    local x, z = site(48)
    x, z = x + 14.5, z + 14.5

    local hall = place('ueb0101', 'ARMY_2', x, z)
    WaitTicks(2)
    local wrong, no, yes = around(x, z)
    gate.row(wrong == 0 and no > 20 and yes > 20, 'round an enemy factory: ' .. no .. ' places too near, ' .. yes .. ' not, wrong about ' .. wrong)
    hall:Destroy()
    WaitTicks(2)

    local mason = place('uel0105', 'ARMY_1', x - 8, z)
    WaitTicks(3)
    IssueBuildMobile({ mason }, { x, GetSurfaceHeight(x, z), z }, 'ueb0101', {})
    for _ = 1, 100 do
        if mason.UnitBeingBuilt then break end
        WaitTicks(1)
    end
    WaitTicks(6) -- so much of it that it does not decay before the rest is asked
    hall = mason.UnitBeingBuilt
    IssueClearCommands({ mason })
    WaitTicks(2)
    wrong, no, yes = around(x, z)
    gate.row(wrong == 0 and hall:GetFractionComplete() < 0.5, 'round one only begun, ' .. hall:GetFractionComplete() .. ': wrong about ' .. wrong)

    -- A site it clashes with, by the skirts alone.
    local bx
    for dx = 0, 9 do
        if clash('ueb1101', x + dx, z, 'ueb0101', x, z) then bx = x + dx end
    end
    IssueBuildMobile({ mason }, { bx, GetSurfaceHeight(bx, z), z }, 'ueb1101', {})
    WaitTicks(1)
    gate.row(table.getn(mason:GetCommandQueue()) == 1, 'an order for a place ' .. bx - x .. ' away from it is taken')
    local t = 0
    while table.getn(mason:GetCommandQueue()) > 0 and t < 600 do
        WaitTicks(1)
        t = t + 1
    end
    gate.row(t < 600 and brain:GetCurrentUnits(categories.ueb1101) == 0, 'and ends there, ' .. t .. ' ticks later, with nothing built there or anywhere')
    bx = bx + 1
    IssueBuildMobile({ mason }, { bx, GetSurfaceHeight(bx, z), z }, 'ueb1101', {})
    for _ = 1, 200 do
        if mason.UnitBeingBuilt and mason.UnitBeingBuilt ~= hall then break end
        WaitTicks(1)
    end
    local plant = mason.UnitBeingBuilt
    local at = plant and plant:GetPosition() or { 0, 0, 0 }
    gate.row(plant and plant ~= hall and at[1] == bx and at[3] == z, 'one step further the skirts touch, and it is begun where it was ordered: ' .. at[1] .. ', ' .. at[3])
    IssueClearCommands({ mason })
    if plant then plant:Destroy() end
    hall:Destroy()

    -- The ground. What a building flattens is asked about round its skirt.
    local water = GetSurfaceHeight(0, 0)
    for tz = 0, 1000, 50 do
        for tx = 0, 1000, 50 do
            if GetSurfaceHeight(tx, tz) > GetTerrainHeight(tx, tz) then water = GetSurfaceHeight(tx, tz) end
        end
    end
    local function ground(id, px, pz)
        local p = __blueprints[id].Physics
        local x0, z0, x1, z1 = skirt(id, px, pz)
        x0, z0, x1, z1 = math.floor(x0), math.floor(z0), math.floor(x1), math.floor(z1)
        local low, high = 10000, -10000
        local function look(hx, hz)
            local h = GetTerrainHeight(hx, hz)
            low, high = math.min(low, h), math.max(high, h)
        end
        local most = p.MaxGroundVariation or 1
        if p.FlattenSkirt then
            for hx = x0 - 1, x1 + 1 do look(hx, z0 - 1) look(hx, z1 + 1) end
            for hz = z0, z1 do look(x0 - 1, hz) look(x1 + 1, hz) end
            local flat = math.ceil(low)
            return math.max(high - flat, flat - low) <= most and low >= water
        end
        for hx = x0, x1 do for hz = z0, z1 do look(hx, hz) end end
        return high - low <= most and low >= water
    end
    local markers = import('/lua/sim/scenarioutilities.lua').GetMarkers()
    for _, id in { 'ueb0101', 'ueb5101' } do
        wrong, no, yes = 0, 0, 0
        for pz = 64, 960, 20 do
            for px = 64, 960, 20 do
                local cx, cz = px + 0.5, pz + 0.5
                if table.getn(GetUnitsInRect(Rect(cx - 24, cz - 24, cx + 24, cz + 24)) or {}) == 0
                    and table.getn(GetReclaimablesInRect(Rect(cx - 6, cz - 6, cx + 6, cz + 6)) or {}) == 0 then
                    local near = false
                    for _, m in markers do
                        if (m.type == 'Mass' or m.type == 'Hydrocarbon') and math.abs(m.position[1] - cx) < 10 and math.abs(m.position[3] - cz) < 10 then near = true end
                    end
                    if not near then
                        local open = ground(id, cx, cz)
                        if open then yes = yes + 1 else no = no + 1 end
                        if may(id, cx, cz) ~= open then wrong = wrong + 1 end
                    end
                end
            end
        end
        gate.row(wrong == 0 and no > 10 and yes > 10, id .. ': ground refused at ' .. no .. ' places, taken at ' .. yes .. ', wrong about ' .. wrong)
    end

    -- A deposit keeps half an ogrid clear of every skirt but an extractor's.
    local mark
    for _, m in markers do
        local p = m.position
        if not mark and m.type == 'Mass' and may('ueb1103', p[1], p[3]) and ground('ueb1101', p[1] + 4, p[3])
            and ground('ueb1101', p[1], p[3]) and ground('ueb1101', p[1] + 2, p[3])
            and table.getn(GetReclaimablesInRect(Rect(p[1] - 6, p[3] - 6, p[1] + 10, p[3] + 6)) or {}) == 0 then mark = p end
    end
    gate.row(mark and may('ueb1103', mark[1], mark[3]) and not may('ueb1103', mark[1] + 2, mark[3]), 'an extractor stands on a deposit and not beside it')
    wrong, no, yes = 0, 0, 0
    for dx = 0, 4 do
        local x0, z0, x1, z1 = skirt('ueb1101', mark[1] + dx, mark[3])
        local open = not (x0 < mark[1] + 1 and mark[1] - 1 < x1 and z0 < mark[3] + 1 and mark[3] - 1 < z1)
        if open then yes = yes + 1 else no = no + 1 end
        if may('ueb1101', mark[1] + dx, mark[3]) ~= open then wrong = wrong + 1 end
    end
    gate.row(wrong == 0 and no > 0 and yes > 0, 'a generator keeps off it: ' .. no .. ' places too near, ' .. yes .. ' not, wrong about ' .. wrong)

    -- What the AI's own order does with a place it cannot have: the nearest it can.
    hall = place('ueb0101', 'ARMY_1', x, z)
    WaitTicks(2)
    brain:BuildStructure(mason, 'ueb1101', { x, z, 0 }, false)
    WaitTicks(1)
    local q = mason:GetCommandQueue()
    gate.row(table.getn(q) == 1, 'BuildStructure for a place that is taken gives an order')
    for _ = 1, 400 do
        if mason.UnitBeingBuilt and mason.UnitBeingBuilt:GetUnitId() == 'ueb1101' then break end
        WaitTicks(1)
    end
    at = mason.UnitBeingBuilt and mason.UnitBeingBuilt:GetPosition() or { x, 0, z }
    gate.row(not clash('ueb1101', at[1], at[3], 'ueb0101', x, z) and VDist2(at[1], at[3], x, z) < 12, 'for the nearest one that is free: ' .. at[1] - x .. ', ' .. at[3] - z .. ' away')
    gate.done()
end)
