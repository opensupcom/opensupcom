-- An order that a script gives from inside a task's own callback replaces the task, and
-- survives it. The game's scripts do this: FAF's OnStartBuild clears the queue of an engineer
-- that may not build the unit, and the Novax centre stops itself in OnStopBuild.
-- Every case wraps one such function of one unit (of the target, for a reclaim). The first time
-- it runs it clears the queue and gives another order; that order must be the whole queue
-- afterwards. The same cases then only clear it, and the unit must be idle.
local cases = {
    { 'build', 'OnStartBuild' }, { 'build', 'OnStopBuild' },
    { 'factory', 'OnStartBuild' }, { 'factory', 'OnStopBuild' },
    { 'upgrade', 'OnStartBuild' },
    { 'repair', 'OnStartBuild' }, { 'repair', 'OnStopBuild' },
    { 'capture', 'OnStartCapture' }, { 'capture', 'OnStopCapture' },
    { 'reclaim', 'OnReclaimed' },
}
gate.want = 2 * table.getn(cases) + 1
gate.ticks = 9000

-- Level dry ground near the army's start, one free patch per case.
local function patches(brain, count)
    local sx, sz = brain:GetArmyStartPos()
    local found = {}
    for ring = 2, 14 do
        for dx = -ring, ring do
            for dz = -ring, ring do
                if math.max(math.abs(dx), math.abs(dz)) == ring then
                    local x, z = sx + 14 * dx, sz + 14 * dz
                    local level = brain:CanBuildStructureAt('ueb0101', { x, 0, z })
                        and brain:CanBuildStructureAt('ueb1101', { x + 5, 0, z })
                    if level and GetSurfaceHeight(x, z) == GetTerrainHeight(x, z) then
                        table.insert(found, { x, z })
                        if table.getn(found) == count then return found end
                    end
                end
            end
        end
    end
    error('only ' .. table.getn(found) .. ' free patches near the start')
end

local function place(bp, army, x, z)
    return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    brain:GiveStorage('Mass', 100000)
    brain:GiveStorage('Energy', 1000000)
    local failed = 0
    local rock
    for _, prop in GetReclaimablesInRect(Rect(0, 0, 1024, 1024)) do
        if IsProp(prop) and prop.MaxMassReclaim and prop.MaxMassReclaim > 0 then
            rock = prop:GetBlueprint().BlueprintId
            break
        end
    end
    local function run(kind, callback, replace, x, z)
        brain:GiveResource('Mass', 100000)
        brain:GiveResource('Energy', 1000000)
        local mobile = kind ~= 'factory' and kind ~= 'upgrade'
        local unit = place(mobile and 'uel0309' or 'ueb0101', 'ARMY_1', x, z)
        unit:SetBuildRate(500)
        WaitTicks(3)
        IssueClearCommands({ unit })
        local fired, measured = false, false
        local function hook(object)
            local shipped = object[callback]
            object[callback] = function(self, a, b, c)
                local result = shipped(self, a, b, c)
                if not fired then
                    fired = true
                    IssueClearCommands({ unit })
                    if replace and mobile then
                        IssueMove({ unit }, { x + 40, GetSurfaceHeight(x + 40, z), z })
                    elseif replace then
                        IssueBuildFactory({ unit }, 'uel0105', 1)
                    end
                end
                return result
            end
        end
        if kind ~= 'reclaim' then hook(unit) end
        if callback == 'OnStopBuild' and (kind == 'build' or kind == 'factory') then
            local shipped_failed = unit.OnFailedToBuild
            unit.OnFailedToBuild = function(self)
                if not measured then failed = failed + 1 end
                return shipped_failed(self)
            end
        end
        local target
        if kind == 'build' then
            IssueBuildMobile({ unit }, { x + 5, GetSurfaceHeight(x + 5, z), z }, 'ueb1101', {})
        elseif kind == 'factory' then
            IssueBuildFactory({ unit }, 'uel0101', 1)
        elseif kind == 'upgrade' then
            IssueUpgrade({ unit }, 'ueb0201')
        elseif kind == 'reclaim' then
            target = CreatePropHPR(rock, x + 3, GetSurfaceHeight(x + 3, z), z, 0, 0, 0)
            WaitTicks(2)
            hook(target)
            IssueReclaim({ unit }, target)
        else
            target = place('ueb1101', kind == 'capture' and 'ARMY_2' or 'ARMY_1', x + 4, z)
            WaitTicks(2)
            if kind == 'repair' then
                target:SetHealth(target, 0.9 * target:GetMaxHealth())
                IssueRepair({ unit }, target)
            else
                IssueCapture({ unit }, target)
            end
        end
        for _ = 1, 300 do
            if fired then break end
            WaitTicks(1)
        end
        WaitTicks(3)
        local left = table.getn(unit:GetCommandQueue())
        gate.row(fired and left == (replace and 1 or 0), kind .. ' ' .. callback ..
            (replace and ' replaces' or ' clears') .. ' the queue: ran=' .. tostring(fired) ..
            ', orders left ' .. left)
        measured = true
        IssueClearCommands({ unit })
        if target and not target:BeenDestroyed() then target:Destroy() end
        unit:Destroy()
    end
    local spots = patches(brain, 2 * table.getn(cases))
    for i, case in cases do
        local a, b = spots[2 * i - 1], spots[2 * i]
        run(case[1], case[2], true, a[1], a[2])
        run(case[1], case[2], false, b[1], b[2])
    end
    gate.row(failed == 0, 'no completed build was reported failed: OnFailedToBuild ran ' .. failed .. ' times')
    gate.done()
end)
