-- A formation name formations.lua does not define means "no formation". The AI's default is one
-- ('NoFormation', platoon.lua), and FAF's own type list adds 'None'.
gate.want = 3
gate.ticks = 900
ForkThread(function()
    WaitTicks(1)
    local sx, sz = ArmyBrains[1]:GetArmyStartPos()
    local function squad(x, z)
        local units = {}
        for i = 0, 2 do
            table.insert(units, CreateUnitHPR('uel0201', 'ARMY_1', x + i * 3, GetSurfaceHeight(x + i * 3, z), z, 0, 0, 0))
        end
        return units
    end
    -- Toward open ground: the first direction whose far end a tank can reach.
    local function goal(units, d)
        for _, dir in { { 1, 0 }, { 0, 1 }, { -1, 0 }, { 0, -1 } } do
            local p = { sx + dir[1] * d, 0, sz + dir[2] * d }
            p[2] = GetSurfaceHeight(p[1], p[3])
            if units[1]:CanPathTo(p) then return p end
        end
    end
    for i, name in { 'NoFormation', 'None', 'AttackFormation' } do
        local units = squad(sx - 4, sz + 8 * i)
        WaitTicks(3)
        local to = goal(units, 45)
        IssueFormMove(units, to, name, 0)
        WaitTicks(250)
        local nearer = 0
        for _, u in units do
            local p = u:GetPosition()
            if VDist2(p[1], p[3], to[1], to[3]) < 20 then nearer = nearer + 1 end
        end
        gate.row(nearer == 3, name .. ': ' .. nearer .. ' of 3 tanks went where they were sent')
        for _, u in units do u:Destroy() end
        WaitTicks(3)
    end
    gate.done()
end)
