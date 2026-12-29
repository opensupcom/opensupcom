-- How the upgrade ordered for army 1's commander stands: DONE, HELD (still ordered), LOST (the AI has
-- taken the order away) or GONE (no commander).
return function(script_order)
    for _, unit in pairs(ArmyBrains[1]:GetListOfUnits(categories.COMMAND, false)) do
        if not unit:BeenDestroyed() then
            if unit:HasEnhancement('AdvancedEngineering') then
                return 'DONE'
            end
            for _, order in pairs(unit:GetCommandQueue() or {}) do
                if order.commandType == script_order then
                    return 'HELD'
                end
            end
            return 'LOST'
        end
    end
    return 'GONE'
end
