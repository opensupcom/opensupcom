-- FindPlaceToBuild answers with the nearest free place its template lists (exe 0x00591834).
gate.want = 7
gate.ticks = 900

local ARMY = 1
local function put(bp, x, z) return CreateUnitHPR(bp, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0) end
local function skirt(bp, x, z)
    local b = __blueprints[bp]
    local function side(at, foot, size, offset)
        local from = math.floor(at - foot / 2 + 0.5) + (size > 0 and offset or 0)
        return from, from + (size > 0 and size or foot)
    end
    local x0, x1 = side(x, b.Footprint.SizeX, b.Physics.SkirtSizeX or 0, b.Physics.SkirtOffsetX or 0)
    local z0, z1 = side(z, b.Footprint.SizeZ, b.Physics.SkirtSizeZ or 0, b.Physics.SkirtOffsetZ or 0)
    return { x0, z0, x1, z1 }
end
local function overlap(a, b) return a[1] < b[3] and b[1] < a[3] and a[2] < b[4] and b[2] < a[4] end

-- Open ground, flat and dry, `size` to each side.
local function site(size)
    for z = size + 40, 984 - size, 16 do
        for x = size + 40, 984 - size, 16 do
            local good = true
            for dz = -size, size, 4 do
                for dx = -size, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5
                    if not good then break end
                end
                if not good then break end
            end
            if good and table.getn(GetUnitsInRect(Rect(x - size, z - size, x + size, z + size)) or {}) == 0 then
                return x, z
            end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[ARMY]
    local template = import('/lua/basetemplates.lua').BaseTemplates[1]
    local x, z = site(28)
    x, z = x + 0.3, z + 0.4 -- a commander stands anywhere
    local cdr = put('uel0001', x, z)
    cdr:SetFireState(1)

    -- What the template offers for a factory, however far.
    local furthest = 0
    for _, group in template do
        for _, name in group[1] do
            if name == 'T1LandFactory' then
                for k = 2, table.getn(group) do
                    furthest = math.max(furthest, VDist2(0, 0, group[k][1], group[k][2]))
                end
            end
        end
    end
    local function ask(kind, bp) return brain:FindPlaceToBuild(kind, bp, template, true, cdr, nil, x, z) end

    local first, again = ask('T1LandFactory', 'ueb0101')
    for i = 1, 40 do again = ask('T1LandFactory', 'ueb0101') end
    gate.row(first and again and first[1] == again[1] and first[2] == again[2], 'asking forty times more gives the same place')

    local taken, last, far, bad, sorted = {}, 0, 0, 0, true
    for i = 1, 6 do
        local bp = math.mod(i, 2) == 1 and 'ueb0101' or 'ueb1101'
        local at = ask(bp == 'ueb0101' and 'T1LandFactory' or 'T1EnergyProduction', bp)
        if not at then bad = bad + 1 break end
        local px, pz = x + at[1], z + at[2]
        local mine = skirt(bp, px, pz)
        for _, other in taken do if overlap(mine, other) then bad = bad + 1 end end
        table.insert(taken, mine)
        local away = VDist2(0, 0, at[1], at[2])
        far = math.max(far, away)
        if bp == 'ueb0101' then sorted = sorted and away >= last last = away end
        put(bp, px, pz)
        WaitTicks(1)
    end
    gate.row(far > 0 and far <= furthest and far < 28, string.format('six buildings, the furthest %.0f away; the template reaches %.0f', far, furthest))
    gate.row(bad == 0, bad .. ' of them on the skirt of another')
    gate.row(sorted, 'each factory no nearer than the one before')

    -- What the army has on order is taken too.
    local at = ask('T1LandFactory', 'ueb0101')
    brain:BuildStructure(cdr, 'ueb0101', { x + at[1], z + at[2], 0 }, false)
    WaitTicks(1)
    local other = ask('T1LandFactory', 'ueb0101')
    gate.row(other and not overlap(skirt('ueb0101', x + at[1], z + at[2]), skirt('ueb0101', x + other[1], z + other[2])),
        'the next place leaves the one on order alone')
    IssueClearCommands({ cdr })
    WaitTicks(2)

    -- The way the shipped AI asks, building close to the builder.
    cdr.EngineerBuildQueue = {}
    local here = table.copy and table.copy(cdr:GetPosition()) or { unpack(cdr:GetPosition()) }
    local names = import('/lua/buildingtemplates.lua').BuildingTemplates[1]
    local far, n = 0, 0
    for i = 1, 5 do
        import('/lua/ai/aibuildstructures.lua').AIExecuteBuildStructure(brain, cdr, 'T1LandFactory', cdr, true, names, template)
    end
    for _, job in cdr.EngineerBuildQueue do
        n = n + 1
        far = math.max(far, VDist2(here[1], here[3], job[2][1], job[2][2]))
    end
    gate.row(n == 5, n .. ' of 5 factories got a place')
    gate.row(n > 0 and far <= furthest + 1, string.format('the furthest is %.0f from the commander', far))
    gate.done()
end)
