-- Who is sent to the ogrid (0,0) stays where he is. The original's navigator does not take it
-- for a goal (exe 0x005aaa0d), so the order goes on without an end until the unit is told
-- something else. And who is sent at a unit goes to where that is: these orders read their
-- target like an attack's (0x006fbc07, 0x006f59e0). The scripts of FAF's Fatboy do that
-- (AIBehaviors.lua, FatboyChildBehavior).
gate.want = 9
gate.ticks = 4000

ForkThread(function()
    WaitTicks(1)
    for i = 2, table.getn(ArmyBrains) do SetAlliance(1, i, 'Ally') end
    -- Level dry ground, 60 by 20.
    local x, z
    for tz = 40, 940, 8 do
        for tx = 40, 900, 8 do
            local good = not x
            for dz = 0, 20, 4 do
                for dx = 0, 60, 4 do
                    local ground = GetTerrainHeight(tx + dx, tz + dz)
                    good = good and GetSurfaceHeight(tx + dx, tz + dz) == ground
                        and math.abs(ground - GetTerrainHeight(tx, tz)) < 1
                end
            end
            if good then x, z = tx, tz end
        end
    end
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 65, z + 25)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(30)
    local function tank(dx, dz)
        return CreateUnitHPR('uel0201', 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local function away(unit, tx, tz)
        local p = unit:GetPosition()
        return math.sqrt((p[1] - tx) * (p[1] - tx) + (p[3] - tz) * (p[3] - tz))
    end
    for i, case in { { 'a move', IssueMove }, { 'an attack-move', IssueAggressiveMove }, { 'a patrol', IssuePatrol } } do
        local name, issue = unpack(case)
        local lost, sent, mark = tank(4.5, 4.5), tank(4.5, 12.5), tank(50.5, 12.5)
        WaitTicks(5)
        issue({ lost }, { 0, 0, 0 })
        issue({ sent }, mark)
        WaitTicks(300)
        gate.row(away(lost, x + 4.5, z + 4.5) < 0.1 and table.getn(lost:GetCommandQueue()) == 1,
            name .. ' to (0,0): it stands ' .. away(lost, x + 4.5, z + 4.5) .. ' off, with ' .. table.getn(lost:GetCommandQueue()) .. ' order')
        gate.row(away(sent, x + 50.5, z + 12.5) < 6, name .. ' at a unit: it is ' .. away(sent, x + 50.5, z + 12.5) .. ' from it')
        IssueClearCommands({ lost })
        issue({ lost }, { x + 24.5, 0, z + 4.5 })
        WaitTicks(200)
        gate.row(away(lost, x + 24.5, z + 4.5) < 5, 'and the next order takes it along: ' .. away(lost, x + 24.5, z + 4.5))
        for _, unit in { lost, sent, mark } do unit:Destroy() end
        WaitTicks(5)
    end
    gate.done()
end)
