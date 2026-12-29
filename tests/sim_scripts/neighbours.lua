-- What is destroyed has BeenDestroyed before its neighbours hear of it: Destroy marks it first
-- (exe 0x0068059f), OnNotAdjacentTo comes after. The game's script lets go of the beams to a
-- neighbour that is gone, and asks just that. And a building has beams to the neighbours it
-- does something for, and to no others: one generator does nothing for another
-- (EnergyMaintenanceBuffCheck in AdjacencyBuffFunctions.lua).
gate.want = 8
gate.ticks = 1000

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
    local x, z = site(40)
    for _, thing in GetReclaimablesInRect(Rect(x - 4, z - 4, x + 44, z + 44)) or {} do
        if thing.Destroy then thing:Destroy() end
    end
    -- Where the skirt of a blueprint begins and how wide it is, from its middle.
    local function skirt(id)
        local bp = __blueprints[id]
        local cells = bp.Footprint.SizeX
        return bp.Physics.SkirtOffsetX - cells / 2, bp.Physics.SkirtSizeX
    end
    local function wide_of(id)
        local _, width = skirt(id)
        return width
    end
    local function place(id, px, pz)
        return CreateUnitHPR(id, 'ARMY_1', px, GetSurfaceHeight(px, pz), pz, 0, 0, 0)
    end
    local fx, fz = x + 20.5, z + 20.5
    local factory = place('ueb0101', fx, fz)
    local from, wide = skirt('ueb0101')
    local first = skirt('ueb1101')
    local gx, gz = fx + from + wide - first, fz + from + 2 - first
    local function beams(to)
        local found, gone = false, 0
        for _, v in factory.AdjacencyBeamsBag or {} do
            if v.Unit:BeenDestroyed() then gone = gone + 1 elseif v.Unit == to then found = true end
        end
        return found, gone
    end

    local generator = place('ueb1101', gx, gz)
    WaitTicks(5)
    gate.row(beams(generator), 'a generator beside a factory has beams to it')
    local heard
    local shipped = factory.OnNotAdjacentTo
    factory.OnNotAdjacentTo = function(self, other)
        heard = other:BeenDestroyed()
        return shipped(self, other)
    end
    local another = place('ueb1101', gx + wide_of('ueb1101'), gz)
    WaitTicks(5)
    local joined = 0
    for _, u in { generator, another } do
        for _, v in u.AdjacencyBeamsBag or {} do
            if v.Unit == generator or v.Unit == another then joined = joined + 1 end
        end
    end
    gate.row(__blueprints.ueb1101.Economy.MaintenanceConsumptionPerSecondEnergy == nil,
             'a generator is not said to need energy itself')
    gate.row(joined == 0, 'two of them side by side have no beams between them: ' .. joined)
    another:Destroy()
    generator:Destroy()
    WaitTicks(1) -- it goes when the tick is over
    gate.row(heard ~= nil, 'the factory hears that it goes')
    gate.row(heard, 'and that it is gone already')
    local _, gone = beams()
    gate.row(gone == 0, 'nothing that is gone is left among its beams: ' .. gone)
    WaitTicks(3)
    generator = place('ueb1101', gx, gz)
    WaitTicks(5)
    gate.row(beams(generator), 'and the next one in the same place gets beams')

    -- When it goes itself it hears of them in the order they were made: a set of units
    -- is kept in the order of their ids (exe 0x005899a8).
    local ring = { generator }
    for _, off in { 6, 0, 4 } do table.insert(ring, place('ueb1101', gx, fz + from + off - first)) end
    for _, off in { 4, 0, 6, 2 } do table.insert(ring, place('ueb1101', fx + from - 2 - first, fz + from + off - first)) end
    WaitTicks(5)
    local order = {}
    factory.OnNotAdjacentTo = function(self, other)
        for i, u in ring do if u == other then table.insert(order, i) end end
        return shipped(self, other)
    end
    factory:Destroy()
    WaitTicks(1)
    local told = table.concat(order, ' ')
    gate.row(told == '1 2 3 4 5 6 7 8', 'it parts with its neighbours in the order they were made: ' .. told)
    gate.done()
end)
