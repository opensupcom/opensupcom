-- When the ground is flattened, who stands there idle stands on the new ground at once, and is
-- not left in it or over it until its next order. A building as well: see stands_on_ground.
gate.want = 4
gate.ticks = 300

ForkThread(function()
    WaitTicks(20)
    local x, z
    for tz = 60, 960, 10 do
        for tx = 60, 960, 10 do
            local ground = GetTerrainHeight(tx, tz)
            if not x and GetSurfaceHeight(tx, tz) == ground and GetSurfaceHeight(tx + 20, tz + 20) == GetTerrainHeight(tx + 20, tz + 20)
                and math.abs(ground - GetTerrainHeight(tx + 12, tz + 12)) < 1 then x, z = tx, tz end
        end
    end
    local function place(bp, dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function over(unit)
        local p = unit:GetPosition()
        return p[2] - GetTerrainHeight(p[1], p[3])
    end
    local inside, beside, hall = place('uel0105', 5.5, 5.5), place('uel0105', 11.5, 5.5), place('ueb1101', 8, 8)
    WaitTicks(20)
    local before = inside:GetPosition()[2]
    local level = GetTerrainHeight(x + 5.5, z + 5.5) + 3
    FlattenMapRect(x, z, 10, 10, level)
    WaitTicks(3)
    gate.row(math.abs(over(inside)) < 0.01 and inside:GetPosition()[2] - before > 2.9,
        'the ground rose 3, the engineer on it ' .. inside:GetPosition()[2] - before .. ', it is ' .. over(inside) .. ' over it')
    gate.row(math.abs(over(beside)) < 0.01, 'one on the slope beside it is ' .. over(beside) .. ' over it')
    gate.row(over(hall) == 0, 'a building in it is ' .. over(hall) .. ' over it')
    FlattenMapRect(x, z, 10, 10, level - 4)
    WaitTicks(3)
    gate.row(math.abs(over(inside)) < 0.01, 'and down again: ' .. over(inside))
    gate.done()
end)
