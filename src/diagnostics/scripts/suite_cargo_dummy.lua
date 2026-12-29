-- Does the AI find a DUMMYUNIT at x, z when it looks for units? 'nodummy' if the game has none.
return function(x, z)
    local dummy = nil
    for _, bp in __blueprints do
        if type(bp) == 'table' and bp.CategoriesHash and bp.CategoriesHash.DUMMYUNIT then
            dummy = bp.BlueprintId
            break
        end
    end
    if not dummy then return 'nodummy' end
    local unit = CreateUnit(dummy, 1, x, GetSurfaceHeight(x, z) + 5, z)
    if not unit then return 'nocreate' end

    local function times_in(list)
        local n = 0
        for _, other in list or {} do
            if other == unit then n = n + 1 end
        end
        return n
    end
    local brain = GetArmyBrain(1)
    local around = times_in(brain:GetUnitsAroundPoint(categories.ALLUNITS, {x, 0, z}, 40, 'Ally'))
    local listed = times_in(brain:GetListOfUnits(categories.ALLUNITS, false))
    local is_dummy = EntityCategoryContains(categories.DUMMYUNIT, unit)
    unit:Destroy()
    return dummy .. '|around=' .. around .. '|list=' .. listed .. '|isDummy=' .. tostring(is_dummy)
end
