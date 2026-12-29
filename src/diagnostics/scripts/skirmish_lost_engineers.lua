-- Engineers without a manager: where they were last, since when, and how many bases and factories the
-- army has. The scripts lose some themselves: when there is no factory, when a base is given up, and
-- all that a lost one builds.
local tools = __osc_skirmish

return function(army, tick)
    local brain = ArmyBrains[army]
    local last = tools.memory('last base of engineers')
    local bases, factories = 0, 0
    for _, base in ipairs(tools.bases(brain)) do
        bases = bases + 1
        local manager = base.managers.FactoryManager
        if manager and manager.GetNumCategoryFactories then
            factories = factories + (manager:GetNumCategoryFactories(categories.ALLUNITS) or 0)
        end
    end
    local with, without, lost = 0, 0, ''
    for _, unit in pairs(brain:GetListOfUnits(categories.ENGINEER, false)) do
        if not unit:BeenDestroyed() then
            local id, data = unit:GetEntityId(), unit.BuilderManagerData
            if data and data.EngineerManager then
                with = with + 1
                last[id] = {base = tostring(data.LocationType or '?'), tick = tick}
            else
                without = without + 1
                local before = last[id]
                if before and not before.reported then
                    before.reported = true
                    lost = lost .. string.format('[#%s was@%s lastSeen=%d gone=%d bmd=%s] ', tostring(id),
                        before.base, before.tick, tick - before.tick, data and 'present' or 'NIL')
                end
            end
        end
    end
    return string.format('registered=%d unregistered=%d bases=%d factories=%d %s',
        with, without, bases, factories, lost)
end
