-- A structure is completed once, whoever adds the last bit. A repairer can finish what another
-- engineer is building; the builder then finds it done, ends its own task and must not complete
-- it a second time.
gate.want = 9
local function place(bp, x, z)
    return CreateUnitHPR(bp, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    brain:GiveStorage('Mass', 100000)
    brain:GiveStorage('Energy', 1000000)
    brain:GiveResource('Mass', 100000)
    brain:GiveResource('Energy', 1000000)
    local sx, sz = brain:GetArmyStartPos()
    local spots = {}
    for d = 20, 90, 6 do
        if brain:CanBuildStructureAt('ueb1101', { sx + d, 0, sz + 30 }) then table.insert(spots, sx + d) end
    end

    -- Who finishes it: the repairer, or (the control) the builder alone.
    local function build(x, z, repaired)
        local builder = place('uel0105', x - 4, z)
        local other = place('uel0105', x + 4, z)
        WaitTicks(3)
        local ended, stopped = 0, 0
        local shipped_stop = builder.OnStopBuild
        builder.OnStopBuild = function(self, target, order)
            stopped = stopped + 1
            return shipped_stop(self, target, order)
        end
        if not repaired then builder:SetBuildRate(100) end
        local built = brain:GetArmyStat('Units_Built', 0).Value
        IssueBuildMobile({ builder }, { x, GetSurfaceHeight(x, z), z }, 'ueb1101', {})
        for _ = 1, 100 do
            if builder.UnitBeingBuilt then break end
            WaitTicks(1)
        end
        local target = builder.UnitBeingBuilt
        local shipped_end = target.OnStopBeingBuilt
        target.OnStopBeingBuilt = function(self, who, layer)
            ended = ended + 1
            return shipped_end(self, who, layer)
        end
        if repaired then
            other:SetBuildRate(300)
            IssueRepair({ other }, target)
        end
        for _ = 1, 400 do
            if ended > 0 then break end
            WaitTicks(1)
        end
        WaitTicks(10)
        local what = repaired and 'finished by a repairer' or 'finished by its builder'
        gate.row(ended == 1, what .. ': OnStopBeingBuilt ran ' .. ended .. ' times')
        gate.row(brain:GetArmyStat('Units_Built', 0).Value - built == 1,
            what .. ': counted as ' .. brain:GetArmyStat('Units_Built', 0).Value - built .. ' built')
        gate.row(stopped == 1 and table.getn(builder:GetCommandQueue()) == 0,
            what .. ': the builder\'s OnStopBuild ran ' .. stopped .. ' times and it has no order left')
    end
    build(spots[1], sz + 30, true)
    build(spots[3], sz + 30, false)

    -- The one who began it is gone, and an ally's engineer finishes it: the script hears of
    -- nobody (the creator is a weak pointer, exe 0x006b0b52), and it counts for whom it is.
    SetAlliance('ARMY_1', 'ARMY_2', 'Ally')
    local ally = ArmyBrains[2]
    ally:GiveStorage('Mass', 100000)
    ally:GiveStorage('Energy', 1000000)
    ally:GiveResource('Mass', 100000)
    ally:GiveResource('Energy', 1000000)
    local x, z = spots[5], sz + 30
    local builder = place('uel0105', x - 4, z)
    local other = CreateUnitHPR('uel0105', 'ARMY_2', x + 4, GetSurfaceHeight(x + 4, z), z, 0, 0, 0)
    WaitTicks(3)
    IssueBuildMobile({ builder }, { x, GetSurfaceHeight(x, z), z }, 'ueb1101', {})
    for _ = 1, 200 do
        if builder.UnitBeingBuilt and builder.UnitBeingBuilt:GetFractionComplete() > 0.1 then break end
        WaitTicks(1)
    end
    local target = builder.UnitBeingBuilt
    builder:Destroy()
    WaitTicks(3)
    local ended, who = 0, nil
    local shipped = target.OnStopBeingBuilt
    target.OnStopBeingBuilt = function(self, maker, layer)
        ended, who = ended + 1, maker
        return shipped(self, maker, layer)
    end
    local mine, theirs = brain:GetArmyStat('Units_Built', 0).Value, ally:GetArmyStat('Units_Built', 0).Value
    other:SetBuildRate(300)
    IssueRepair({ other }, target)
    for _ = 1, 400 do
        if ended > 0 then break end
        WaitTicks(1)
    end
    WaitTicks(10)
    gate.row(ended == 1 and target:GetFractionComplete() == 1, 'an ally finishes what is left: OnStopBeingBuilt ran ' .. ended .. ' times')
    gate.row(ended == 1 and who == nil, 'who began it is gone, and it hears of ' .. (who == other and 'the ally' or who and 'somebody' or 'nobody'))
    mine, theirs = brain:GetArmyStat('Units_Built', 0).Value - mine, ally:GetArmyStat('Units_Built', 0).Value - theirs
    gate.row(mine == 1 and theirs == 0, 'it counts for whom it is, ' .. mine .. ', and not for the ally, ' .. theirs)
    gate.done()
end)
