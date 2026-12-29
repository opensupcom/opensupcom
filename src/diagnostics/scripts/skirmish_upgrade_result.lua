-- Whether army 1's commander has the upgrade, and a line on how far it is: progress, state, what is in
-- store, and what the commander is at.
return function()
    local brain = ArmyBrains[1]
    local done, enhancing, progress, state = false, false, '-', '-'
    local seen = false
    for _, unit in pairs(brain:GetListOfUnits(categories.COMMAND, false)) do
        if not unit:BeenDestroyed() then
            done = done or unit:HasEnhancement('AdvancedEngineering')
            enhancing = enhancing or unit:IsUnitState('Enhancing')
            if unit.WorkProgress then
                progress = string.format('%.2f', unit.WorkProgress)
            end
            if not seen then
                seen = true
                state = string.format('q=%d latch=%s plat=%s', table.getn(unit:GetCommandQueue() or {}),
                    tostring(unit.UnitBeingBuiltBehavior or false),
                    tostring(unit.PlatoonHandle and unit.PlatoonHandle.BuilderName or 'none'))
            end
        end
    end
    return done and true or false, string.format('%s|%s|%.0f/%.0f|%s', progress,
        enhancing and 'enhancing' or 'idle', brain:GetEconomyStored('MASS'), brain:GetEconomyStored('ENERGY'), state)
end
