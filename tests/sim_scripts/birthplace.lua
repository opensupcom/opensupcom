-- What has no size takes no ground (exe 0x006ae200 fills a rectangle of 0 by 0). In FAF a
-- carrier has its factory on deck as a unit of its own, nine ogrids astern of its middle, and
-- that must not claim a place.
gate.want = 2
gate.ticks = 4000

local function sea(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    good = GetSurfaceHeight(x + dx, z + dz) - GetTerrainHeight(x + dx, z + dz) > 5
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
    local x, z = sea(80)
    local function float(id, dx, dz)
        return CreateUnitHPR(id, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function far(unit, dx, dz)
        local at = unit:GetPosition()
        return VDist2(at[1], at[3], x + dx, z + dz)
    end
    local function arrive(unit, dx, dz)
        IssueMove({ unit }, { x + dx, 0, z + dz })
        for _ = 1, 900 do
            WaitTicks(1)
            if table.getn(unit:GetCommandQueue()) == 0 then break end
        end
        return far(unit, dx, dz)
    end
    local ship = float('uas0303', 20, 25)
    WaitTicks(10)
    local off = arrive(ship, 20, 70)
    gate.row(off < 2, 'the ship leaves the place where it was made: ' .. off .. ' from where it was sent')
    -- Another on the ogrids where its factory was made, and to either side of them.
    local boat, worst = float('ues0103', 40, 15.5), 0
    WaitTicks(5)
    for _, dx in { 19.5, 20.5, 21.5 } do
        worst = math.max(worst, arrive(boat, dx, 15.5))
        arrive(boat, 40, 15.5)
    end
    gate.row(worst < 1.5, 'and a frigate can go there: ' .. worst .. ' away at the most')
    gate.done()
end)
