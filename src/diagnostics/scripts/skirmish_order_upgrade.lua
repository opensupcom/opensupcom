-- Orders the upgrade AdvancedEngineering for the commander of army 1, by the order an AI uses, and keeps
-- the commander free for it. Returns the commander's id, or 'NO-ACU'.
local function find_commander(brain)
    for _, unit in pairs(brain:GetListOfUnits(categories.COMMAND, false)) do
        if not unit:BeenDestroyed() then
            return unit
        end
    end
end

-- FAF's scripts leave a unit alone while UnitBeingBuiltBehavior is set. Vanilla's do not ask for it,
-- so its manager gets FAF's way here.
local function respect_behaviour(manager)
    if not manager or manager.OscAssign then
        return
    end
    manager.OscAssign = manager.AssignEngineerTask
    manager.AssignEngineerTask = function(self, unit)
        if unit.UnitBeingBuiltBehavior == true then
            self:ForkThread(self.EngineerWaiting, unit)
        else
            self.OscAssign(self, unit)
        end
    end
end

return function()
    local brain = ArmyBrains[1]
    local commander = find_commander(brain)
    if not commander then
        return 'NO-ACU'
    end
    IssueStop({commander})
    IssueClearCommands({commander})
    -- The commander's own thread would stop it every 10 ticks.
    if commander.CommanderThread and commander.CommanderThread.Destroy then
        pcall(commander.CommanderThread.Destroy, commander.CommanderThread)
    end
    commander.CommanderThread = nil
    commander.UnitBeingBuiltBehavior = true
    -- In a platoon of its own: from the pool vanilla would send it to defend a base.
    brain:AssignUnitsToPlatoon(brain:MakePlatoon('', ''), {commander}, 'Support', 'None')
    -- With an empty list of buildings FAF's platoon does not clear its orders.
    if commander.EngineerBuildQueue then
        commander.EngineerBuildQueue = {}
    end
    respect_behaviour(commander.BuilderManagerData and commander.BuilderManagerData.EngineerManager)
    -- It must live; that is not what is tested.
    commander:SetCanTakeDamage(false)
    IssueScript({commander}, {TaskName = 'EnhanceTask', Enhancement = 'AdvancedEngineering'})
    return tostring(commander:GetEntityId())
end
