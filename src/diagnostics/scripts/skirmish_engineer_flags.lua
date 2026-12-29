-- How many engineers there are, and how many have one of the fields set for which the scripts give
-- them no work.
return function(army)
    local brain = ArmyBrains[army]
    local all, building, no_platoon, assisting, behaviour, combat = 0, 0, 0, 0, 0, 0
    for _, unit in ipairs(brain:GetListOfUnits(categories.ENGINEER, false) or {}) do
        all = all + 1
        if unit.UnitBeingBuilt then building = building + 1 end
        if not unit.PlatoonHandle then no_platoon = no_platoon + 1 end
        if unit.UnitBeingAssist then assisting = assisting + 1 end
        if unit.UnitBeingBuiltBehavior then behaviour = behaviour + 1 end
        if unit.Combat then combat = combat + 1 end
    end
    return string.format('%d %d %d | GUARD assist=%d behav=%d combat=%d | LowEnergyMode=%d EnergyDepleted=%d',
        all, building, no_platoon, assisting, behaviour, combat,
        brain.LowEnergyMode and 1 or 0, brain.EnergyDepleted and 1 or 0)
end
