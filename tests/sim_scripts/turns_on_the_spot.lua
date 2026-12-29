-- What turns on the spot before it goes is not standing still. A way is over after thirty ticks
-- on one spot. The original asks for the place only (exe 0x005b55d2), and by reading, the order
-- of vanilla's Tempest and Scathis ends there while they still turn. This rule is ours: they
-- get to where they are sent. FAF's do not turn on the spot.
gate.want = 3
gate.ticks = 6000

ForkThread(function()
    WaitTicks(1)
    local sea
    for z = 20, 1000, 20 do
        for x = 20, 1000, 20 do
            if GetSurfaceHeight(x, z) > GetTerrainHeight(x, z) then sea = GetSurfaceHeight(x, z) end
        end
    end
    for _, case in { { 'uas0401', 'the Tempest', -15 }, { 'url0401', 'the Scathis', 3 }, { 'uel0201', 'a tank', 3 } } do
        local id, name, up = unpack(case)
        local x, z
        for tz = 60, 700, 20 do
            for tx = 60, 700, 20 do
                if not x and table.getn(GetUnitsInRect(Rect(tx - 10, tz - 10, tx + 250, tz + 250)) or {}) == 0 then x, z = tx, tz end
            end
        end
        FlattenMapRect(x, z, 240, 240, sea + up)
        for _, prop in GetReclaimablesInRect(Rect(x, z, x + 240, z + 240)) or {} do
            if IsProp(prop) then prop:Destroy() end
        end
        WaitTicks(5)
        -- They look along +z and are sent ahead, aside, back and all the way round.
        local units = {}
        for i, way in { { 0, 1 }, { 1, 0 }, { -0.7, -0.7 }, { 0, -1 } } do
            local cx, cz = x + 60 + 120 * math.mod(i - 1, 2), z + 60 + 120 * math.floor((i - 1) / 2)
            local u = CreateUnitHPR(id, 'ARMY_1', cx, GetSurfaceHeight(cx, cz), cz, 0, 0, 0)
            units[i] = { u = u, to = { cx + 30 * way[1], GetSurfaceHeight(cx, cz), cz + 30 * way[2] } }
        end
        WaitTicks(20)
        for _, one in units do IssueMove({ one.u }, one.to) end
        local ticks, busy = 0
        repeat
            WaitTicks(5)
            ticks = ticks + 5
            busy = 0
            for _, one in units do busy = busy + table.getn(one.u:GetCommandQueue()) end
        until busy == 0 or ticks > 1200
        local there, far = 0, ''
        for _, one in units do
            local p = one.u:GetPosition()
            local off = VDist2(p[1], p[3], one.to[1], one.to[3])
            if off < 3 then there = there + 1 end
            far = far .. string.format(' %.1f', off)
            one.u:Destroy()
        end
        gate.row(there == 4, name .. ' gets to ' .. there .. ' of 4 places 30 away, in ' .. ticks .. ' ticks; it ends' .. far .. ' from them')
        WaitTicks(5)
    end
    gate.done()
end)
