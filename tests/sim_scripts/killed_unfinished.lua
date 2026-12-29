-- An engineer's work is killed before it is finished, and it is told to build the same in the
-- same place. It begins a new one, also where the dead one still lies: a Czar of vanilla's does
-- for the rest of the match, because its script waits for it to fall.
gate.want = 8
gate.ticks = 3000

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    local x, z
    for at = 60, 900, 10 do
        for across = 60, 900, 10 do
            if not x and brain:CanBuildStructureAt('ueb0101', { across, 0, at }) and
                brain:CanBuildStructureAt('ueb0101', { across + 14, 0, at }) then
                x, z = across, at
            end
        end
    end
    ForkThread(function()
        while true do
            brain:GiveResource('MASS', 9000)
            brain:GiveResource('ENERGY', 9000)
            WaitTicks(5)
        end
    end)
    for _, case in { { 'uaa0310', 'ual0309' }, { 'uel0401', 'uel0309' } } do
        local bp, maker = unpack(case)
        local mason = CreateUnitHPR(maker, 'ARMY_1', x + 16, GetSurfaceHeight(x + 16, z), z, 0, 0, 0)
        local failed, shipped = 0, mason.OnFailedToBuild
        mason.OnFailedToBuild = function(self)
            failed = failed + 1
            return shipped(self)
        end
        local function begin(but_for)
            IssueBuildMobile({ mason }, { x, 0, z }, bp, {})
            for _ = 1, 600 do
                WaitTicks(1)
                local unit = mason:GetUnitBeingBuilt()
                if unit and unit ~= but_for and unit:GetFractionComplete() > 0.0005 then return unit end
            end
        end
        local first = begin()
        gate.row(first and not first:IsDead(), bp .. ' is begun')
        first:Kill()
        WaitTicks(5)
        IssueClearCommands({ mason })
        failed = 0
        local second = begin(first)
        gate.row(second and not second:IsDead(), bp .. ', killed, is begun anew')
        gate.row(failed == 0, bp .. ': orders that failed: ' .. failed)
        local before = second and second:GetFractionComplete() or 1
        WaitTicks(20)
        gate.row(second and second:GetFractionComplete() > before, bp .. ' grows')
        IssueClearCommands({ mason })
        mason:Destroy()
        if second then second:Destroy() end
        if not first:BeenDestroyed() then first:Destroy() end
        WaitTicks(5)
    end
    gate.done()
end)
