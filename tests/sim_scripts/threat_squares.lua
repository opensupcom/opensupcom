-- GetThreatsAroundPosition gives squares with something in them, and
-- GetThreatAtPosition with no rings says the same of each. FAF's platoons ask
-- the second whether what they found with the first is still there.
gate.want = 6
gate.ticks = 600

ForkThread(function()
    WaitTicks(5)
    local side = math.max(ScenarioInfo.size[1], ScenarioInfo.size[2])
    local size = math.max(32, side / 16)
    -- Dry ground in a corner of a square, a few squares from any army.
    local x, z
    for sz = 3, 12 do
        for sx = 3, 12 do
            local tx, tz = sx * size + 6, sz * size + 6
            local far = GetSurfaceHeight(tx, tz) == GetTerrainHeight(tx, tz)
            for _, brain in ArmyBrains do
                local ax, az = brain:GetArmyStartPos()
                far = far and VDist2(tx, tz, ax, az) > 3 * size
            end
            if far and not x then x, z = tx, tz end
        end
    end
    CreateUnitHPR('ueb1103', 'ARMY_2', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    gate.watch(x, z, 20)
    WaitTicks(75)
    local brain = ArmyBrains[1]
    local function at(px, pz, rings) return brain:GetThreatAtPosition({ px, 0, pz }, rings, true, 'Economy') end
    local around = brain:GetThreatsAroundPosition({ x + 3, 0, z + 3 }, 1, true, 'Economy')
    local found = around[1]
    gate.row(table.getn(around) == 1 and found[3] > 0, 'one square with an extractor in it: ' .. table.getn(around))
    gate.row(found and math.abs(found[1] - x) < size / 2 and math.abs(found[2] - z) < size / 2
        and math.mod(found[1] - size / 2, size) == 0, 'it is ' .. size .. ' wide and given by its middle, ' .. found[1] .. ',' .. found[2])
    gate.row(at(found[1], found[2], 0) == found[3], 'asked about without rings it says the same: ' .. at(found[1], found[2], 0) .. ' and ' .. found[3])
    gate.row(at(x + size - 8, z + size - 8, 0) == found[3], 'from the opposite corner as well')
    gate.row(at(x - 8, z, 0) == 0, 'the square beside it has nothing: ' .. at(x - 8, z, 0))
    gate.row(at(x - 8, z, 1) == found[3], 'but with one ring it does: ' .. at(x - 8, z, 1))
    gate.done()
end)
