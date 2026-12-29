-- An aircraft that is to guard a place or a unit stays about it. CirclingTurnMult is only for
-- what flies round an enemy (Moho 0x1029d15a).
gate.want = 10
gate.ticks = 3000

ForkThread(function()
    WaitTicks(1)
    local cx, cz = 512, 512
    local function place(id, dx, dz, up)
        return CreateUnitHPR(id, 'ARMY_1', cx + dx, GetSurfaceHeight(cx + dx, cz + dz) + (up or 0), cz + dz, 0, 0, 0)
    end
    local cases = {}
    for i, id in { 'uaa0102', 'uea0102', 'uea0103', 'uea0303', 'uea0203' } do
        local dx = 80 * i - 240
        local to = { cx + dx, GetSurfaceHeight(cx + dx, cz - 20), cz - 20 }
        table.insert(cases, { id .. ' at a place astern', place(id, dx, 0, 10), to })
        local about = place('uel0101', dx, 120)
        table.insert(cases, { id .. ' at a scout car', place(id, dx, 100, 10), about:GetPosition(), about })
    end
    WaitTicks(30)
    for _, case in cases do IssueGuard({ case[2] }, case[4] or case[3]) end
    WaitTicks(200) -- it is there by now
    local most, nose = {}, {}
    for i in cases do most[i], nose[i] = 0, 0 end
    for _ = 1, 300 do
        WaitTicks(1)
        for i, case in cases do
            local at, q = case[2]:GetPosition(), case[2]:GetOrientation()
            most[i] = math.max(most[i], VDist2(at[1], at[3], case[3][1], case[3][3]))
            nose[i] = math.min(nose[i], 2 * (q[2] * q[3] - q[4] * q[1]))
        end
    end
    for i, case in cases do
        gate.row(most[i] < 45 and nose[i] > -0.7 and table.getn(case[2]:GetCommandQueue()) == 1 and case[2]:GetCurrentLayer() == 'Air',
            case[1] .. ' is ' .. most[i] .. ' away at the most, its nose ' .. nose[i] .. ' down')
    end
    gate.done()
end)
