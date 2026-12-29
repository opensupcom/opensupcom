-- What an AI is told of threats comes from what its army has detected, by squares, and is
-- worked out every three seconds. The four questions, and what a script adds with
-- AssignThreatAtPosition.
gate.want = 21
gate.ticks = 6000

ForkThread(function()
    WaitTicks(5)
    local brain = ArmyBrains[1]
    local side = math.max(ScenarioInfo.size[1], ScenarioInfo.size[2])
    local size = math.max(32, side / 16)
    -- The middle of a square, a few squares from any army, with dry ground in it
    -- and four more in a row beside it.
    local x, z
    for sz = 3, 12 do
        for sx = 3, 11 do
            local tx, tz = (sx + 0.5) * size, (sz + 0.5) * size
            local far = GetSurfaceHeight(tx, tz) == GetTerrainHeight(tx, tz)
            for _, other in ArmyBrains do
                local ax, az = other:GetArmyStartPos()
                far = far and VDist2(tx, tz, ax, az) > 2 * size
            end
            if far and not x then x, z = tx, tz end
        end
    end
    local function place(bp, army) return CreateUnitHPR(bp, army or 'ARMY_2', x, GetSurfaceHeight(x, z), z, 0, 0, 0) end
    local function levels(unit)
        local d = unit:GetBlueprint().Defense
        return d.EconomyThreatLevel or 0, (d.AirThreatLevel or 0) + (d.SurfaceThreatLevel or 0) + (d.SubThreatLevel or 0) + (d.EconomyThreatLevel or 0)
    end
    local function at(kind, army) return brain:GetThreatAtPosition({ x, 0, z }, 0, true, kind, army) end
    local function same(a, b) return math.abs(a - b) < 0.01 * math.max(1, math.abs(b)) end
    local function eyes(radar)
        local spec = { X = x, Z = z, Radius = 20, LifeTime = -1, Army = 1, Omni = false, Radar = radar, Vision = not radar, WaterVision = false }
        return import('/lua/sim/VizMarker.lua').VizMarker(spec)
    end
    -- Two updates and the time to detect.
    local function settle() WaitTicks(75) end

    local mex = place('ueb1103')
    local economy, all = levels(mex)
    settle()
    gate.row(at('Overall') == 0 and economy > 0, 'nobody has seen the extractor: ' .. at('Overall'))
    local radar = eyes(true)
    settle()
    gate.row(same(at('Unknown'), all) and same(at('Overall'), all) and same(at('Structures'), all) and at('StructuresNotMex') == 0,
        'a dot on the radar: Unknown ' .. at('Unknown') .. ' of ' .. all .. ', Overall ' .. at('Overall') .. ', Structures ' .. at('Structures') .. ', but a mex')
    gate.row(at('Economy') == 0, 'and nothing says what it is: Economy ' .. at('Economy'))
    local watch = eyes(false)
    settle()
    gate.row(same(at('Economy'), economy) and at('Unknown') == 0, 'seen: Economy ' .. at('Economy') .. ' of ' .. economy .. ', Unknown ' .. at('Unknown'))
    gate.row(same(at('Overall', 2), all) and at('Overall', 3) == 0, 'the second army\'s, and not the third\'s: ' .. at('Overall', 2) .. ', ' .. at('Overall', 3))
    radar:Destroy()
    watch:Destroy()
    settle()
    mex:Destroy()
    WaitTicks(400)
    gate.row(same(at('Overall'), all), 'gone, but nobody has looked: ' .. at('Overall'))
    watch = eyes(false)
    settle()
    gate.row(at('Overall') == 0, 'until somebody does: ' .. at('Overall'))

    -- Neutral counts, an ally does not.
    SetAlliance('ARMY_1', 'ARMY_3', 'Neutral')
    mex = place('ueb1103', 'ARMY_3')
    settle()
    gate.row(same(at('Overall'), all), 'a neutral\'s counts: ' .. at('Overall'))
    SetAlliance('ARMY_1', 'ARMY_3', 'Ally')
    settle()
    gate.row(at('Overall') == 0, 'an ally\'s does not: ' .. at('Overall'))
    SetAlliance('ARMY_1', 'ARMY_3', 'Enemy')
    mex:Destroy()

    -- A tank that gets out of sight: 10 updates as it was, then 2 in a hundred less each.
    local tank = place('uel0201')
    local _, worth = levels(tank)
    settle()
    gate.row(same(at('Land'), worth) and same(at('Overall'), worth), 'a tank: Land ' .. at('Land') .. ' of ' .. worth)
    watch:Destroy()
    WaitTicks(5)
    Warp(tank, { x + size, GetSurfaceHeight(x + size, z), z })
    WaitTicks(240)
    gate.row(same(at('Land'), worth), 'out of sight and elsewhere, it counts where it was: ' .. at('Land'))
    WaitTicks(360)
    local left = at('Land') / worth
    gate.row(left < 0.87 and left > 0.73, 'and fades: ' .. left)
    WaitTicks(1500)
    gate.row(at('Land') == 0, 'to nothing: ' .. at('Land'))
    tank:Destroy()

    -- What scripts add. The sum of all kinds follows at the next update.
    while math.mod(GetGameTick(), 30) ~= 5 do WaitTicks(1) end
    local function add(squares, amount) brain:AssignThreatAtPosition({ x + squares * size, 0, z }, amount, 0.25, 'AntiAir') end
    add(0, 100)
    local now, sum = at('AntiAir'), at('Overall')
    gate.row(same(now, 100) and sum == 0, 'assigned: AntiAir ' .. now .. ', Overall ' .. sum)
    WaitTicks(30)
    now, sum = at('AntiAir'), at('Overall')
    gate.row(same(now, 75) and same(sum, 75) and at('OverallNotAssigned') == 0, 'an update later a quarter is gone: ' .. now .. ', Overall ' .. sum)
    WaitTicks(90)
    gate.row(at('AntiAir') == 0, 'three later all of it: ' .. at('AntiAir'))
    for k = 0, 4 do add(k, 10 * (k + 1)) end
    brain:AssignThreatAtPosition({ x + size, 0, z + size }, 1000, 0.25, 'AntiAir')
    local way = brain:GetThreatBetweenPositions({ x, 0, z }, { x + 4 * size, 0, z }, false, 'AntiAir')
    gate.row(same(way, 150), 'the way through five squares has the sum of them: ' .. way)
    local list = brain:GetThreatsAroundPosition({ x + 2 * size, 0, z }, 2, false, 'AntiAir')
    local falls = table.getn(list) == 6
    for k = 2, table.getn(list) do falls = falls and list[k][3] <= list[k - 1][3] end
    gate.row(falls and same(list[1][3], 1000), 'the squares around come worst first: ' .. table.getn(list) .. ', first ' .. list[1][3])
    local place_of, most = brain:GetHighestThreatPosition(0, false, 'AntiAir')
    gate.row(same(most, 1000) and place_of[1] == x + size and place_of[3] == z + size, 'the worst on the map is a square, given by its middle: ' .. place_of[1] - x .. ', ' .. place_of[3] - z)

    -- Outside the playable part nothing is known, unless the army ignores that.
    watch = eyes(false)
    SetPlayableRect(size, z + 2 * size, side - size, side - size)
    mex = place('ueb1103')
    settle()
    local function anywhere() return brain:GetThreatAtPosition({ x, 0, z }, 0, false, 'Economy') end
    gate.row(anywhere() == 0, 'outside the playable part: ' .. anywhere())
    SetIgnorePlayableRect('ARMY_1', true)
    settle()
    gate.row(same(anywhere(), economy) and at('Economy') == 0, 'the army ignores that: ' .. anywhere() .. ', and ' .. at('Economy') .. ' when only the playable part is asked about')
    gate.done()
end)
