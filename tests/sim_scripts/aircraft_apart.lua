-- Nothing pushes an aircraft: no other aircraft and no ground unit, in the air or parked (exe
-- 0x006bfaa0, 0x0059e9a3). What keeps them apart is each one's place in a formation, and a free
-- place on the ground for each that comes down (0x006c5ffe).
gate.want = 12
gate.ticks = 6000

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
    local x, z = site(80)
    WaitTicks(20)
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function place(bp, dx, dz)
        local p = spot(dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', p[1], p[2], p[3], 0, 0, 0)
    end
    local function within(ticks, test)
        for tick = 1, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function away(unit, p)
        local q = unit:GetPosition()
        return VDist2(q[1], q[3], p[1], p[3])
    end
    local function all(units, test)
        for _, u in units do if not test(u) then return false end end
        return true
    end
    local function closest(units)
        local best = 1e9
        for i, a in units do
            for j, b in units do
                if i < j then best = math.min(best, away(a, b:GetPosition())) end
            end
        end
        return best
    end
    local function idle(unit) return table.getn(unit:GetCommandQueue()) == 0 end
    local function down(unit) return unit:GetCurrentLayer() == 'Land' end
    local function side(unit)
        local foot = unit:GetBlueprint().Footprint
        return math.max(foot.SizeX, foot.SizeZ)
    end
    local function drop(units) for _, u in units do u:Destroy() end WaitTicks(2) end

    -- A slow one sent beside a parked one.
    local parked, slow = place('uea0107', 40, 40), place('uea0107', 10, 40)
    gate.row(within(300, function() return down(parked) and idle(parked) end), 'one is parked')
    local rest = parked:GetPosition()
    rest = { rest[1], rest[2], rest[3] }
    IssueMove({ slow }, { rest[1] + 2, rest[2], rest[3] + 2 })
    local came = within(400, function() return idle(slow) end)
    gate.row(came, 'a slow one sent beside it gets there, and its order ends: ' .. tostring(came) .. ' ticks')
    local landed = within(400, function() return down(slow) end)
    gate.row(landed and away(slow, rest) >= side(slow), string.format('it comes down after %s ticks beside the other, not on it: %.1f from it',
        tostring(landed), away(slow, rest)))
    gate.row(away(parked, rest) < 0.05, string.format('and the parked one has not moved: %.2f', away(parked, rest)))

    -- A tank drives at a parked one.
    local tank = place('uel0201', 40, 60)
    WaitTicks(3)
    IssueMove({ tank }, spot(40, 20))
    within(400, function() return idle(tank) end)
    gate.row(away(parked, rest) < 0.05, string.format('no tank pushes it: %.2f', away(parked, rest)))
    drop({ tank, slow })

    -- One without wings, which flies straight, passes three others.
    local others = { parked, place('uea0107', 30, 43), place('uea0107', 50, 43) }
    local passer = place('uea0107', 10, 40)
    WaitTicks(60)
    IssueClearCommands({ passer })
    IssueMove({ passer }, spot(10, 40))
    within(200, function() return idle(passer) end)
    local line = passer:GetPosition()[3]
    IssueMove({ passer }, { x + 74, 0, line })
    local off = 0
    within(300, function()
        local q = passer:GetPosition()
        if q[1] > x + 20 and q[1] < x + 60 then off = math.max(off, math.abs(q[3] - line)) end
        return q[1] > x + 60
    end)
    gate.row(off < 1, string.format('one that flies past them keeps its line: at most %.2f off it', off))
    drop(others)
    drop({ passer })

    -- Four told to go to the same point all get there. On the ground each has its own.
    local four = {}
    for i = 1, 4 do four[i] = place('uea0107', 5 + i * 5, 10) end
    WaitTicks(3)
    IssueMove(four, spot(40, 40))
    local there = within(600, function() return all(four, idle) end)
    gate.row(there, 'four sent to one point all get there: ' .. tostring(there) .. ' ticks')
    landed = within(900, function() return all(four, down) end)
    WaitTicks(10)
    gate.row(landed and closest(four) >= side(four[1]), string.format('and each comes down at a place of its own: the closest are %.1f apart', closest(four)))
    drop(four)

    -- In a formation each has a place of its own in the air.
    local group = {}
    for i = 1, 6 do group[i] = place('uea0102', 5 + i * 4, 10) end
    WaitTicks(3)
    IssueFormMove(group, spot(40, 60), 'AttackFormation', 0)
    local apart = 1e9
    there = within(600, function()
        if group[1]:GetPosition()[3] > z + 30 then apart = math.min(apart, closest(group)) end
        return all(group, idle)
    end)
    gate.row(there and closest(group) > 1, string.format('six in a formation get there in %s ticks, the closest %.1f apart', tostring(there), closest(group)))
    gate.row(apart > 0.5, string.format('and keep apart on the way: never closer than %.1f', apart))
    drop(group)

    -- No room to land: it stays up and looks again.
    local roof = place('ueb0101', 40, 40)
    local above = place('uea0101', 40, 30)
    WaitTicks(3)
    IssueMove({ above }, roof:GetPosition())
    landed = within(600, function() return idle(above) and down(above) end)
    local q, h, foot = above:GetPosition(), roof:GetPosition(), roof:GetBlueprint().Footprint
    gate.row(landed and (math.abs(q[1] - h[1]) > foot.SizeX / 2 or math.abs(q[3] - h[3]) > foot.SizeZ / 2),
        string.format('over a factory it comes down beside it: %.1f %.1f from its middle', q[1] - h[1], q[3] - h[3]))
    IssueMove({ above }, spot(10, 10))
    gate.row(within(100, function() return not down(above) end), 'and flies again when it is told to')
    gate.done()
end)
