-- A wreck lies as its unit died. The scripts play the death, make the wreck and copy the pose
-- (TryCopyPose, exe 0x00764670).
gate.want = 6
gate.ticks = 3000

ForkThread(function()
    WaitTicks(60)
    local at = ArmyBrains[1]:GetListOfUnits(categories.COMMAND, false)[1]:GetPosition()
    local copied = {}
    local copy = TryCopyPose
    rawset(_G, 'TryCopyPose', function(unit, prop, world)
        local done = copy(unit, prop, world)
        copied[unit:GetUnitId()] = { done = done, prop = prop }
        return done
    end)
    local kinds = { 'ual0106', 'url0107', 'uel0201', 'uel0303' }
    local units = {}
    for k, bp in kinds do
        local x, z = at[1] + 10 + 8 * k, at[3] + 20
        units[k] = CreateUnitHPR(bp, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    end
    WaitTicks(20)
    for _, unit in units do unit:Kill() end
    for _ = 1, 400 do
        WaitTicks(1)
        if table.getsize(copied) == table.getn(kinds) then break end
    end
    for _, bp in kinds do
        local one = copied[bp]
        gate.row(one and one.done == true, bp .. ' left a wreck in the pose it died in')
    end

    -- Another skeleton takes no pose, and nobody raises.
    local x, z = at[1] + 20, at[3] + 40
    local tank = CreateUnitHPR('uel0201', 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    WaitTicks(2)
    gate.row(copied.ual0106 and copy(tank, copied.ual0106.prop, false) == false, 'a tank gives a walker no pose')
    gate.row(copy(tank, tank, false) == false, 'nor a unit to a unit')
    gate.done()
end)
