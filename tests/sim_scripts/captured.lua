-- What becomes of a building that is captured: it is the captor's, finished and
-- where it was, and the other side has it no more. The scripts clone it for its
-- new army (Unit.OnCaptured), so the captive itself is gone.
gate.want = 5
gate.ticks = 3000

ForkThread(function()
    WaitTicks(60)
    local at = ArmyBrains[1]:GetListOfUnits(categories.COMMAND, false)[1]:GetPosition()
    local x, z = math.floor(at[1]) + 20.5, math.floor(at[3]) + 20.5
    local function place(id, army, px, pz)
        return CreateUnitHPR(id, army, px, GetTerrainHeight(px, pz), pz, 0, 0, 0)
    end
    local function owned(army)
        return table.getn(ArmyBrains[army]:GetListOfUnits(categories.ueb1101, false))
    end
    local captive = place('ueb1101', 'ARMY_2', x, z)
    local captor = place('uel0105', 'ARMY_1', x + 4, z)
    captor:SetBuildRate(200)
    WaitTicks(10)
    local before, id = owned(1), captive:GetEntityId()
    gate.row(owned(2) == 1, 'the other side has one')
    IssueCapture({ captor }, captive)
    local ticks = 0
    while not captive:BeenDestroyed() and ticks < 2000 do
        WaitTicks(1)
        ticks = ticks + 1
    end
    WaitTicks(5)
    local prize
    for _, unit in GetUnitsInRect(Rect(x - 1, z - 1, x + 1, z + 1)) or {} do
        if unit:GetUnitId() == 'ueb1101' and not unit:BeenDestroyed() then prize = unit end
    end
    gate.row(prize and prize:GetArmy() == 1 and prize:GetEntityId() ~= id, 'captured after ' .. ticks .. ' ticks, it is the captor\'s')
    gate.row(prize and prize:GetFractionComplete() == 1 and prize:GetHealth() > 0, 'and whole')
    gate.row(owned(1) == before + 1 and owned(2) == 0, 'one side has one more, the other none')
    gate.row(prize and prize:GetAIBrain() == ArmyBrains[1], 'and it works for its new army')
    gate.done()
end)
