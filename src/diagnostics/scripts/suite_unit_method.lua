-- One unit of each blueprint, made and destroyed again at x, z: does its class have the method?
-- Returns how many could be made, how many have it, how many of the others are DUMMYUNIT, and the
-- first twenty of the rest. Units only; the blueprints of props look much the same.
return function(method, x, z)
    local ids = {}
    for _, bp in __blueprints do
        if type(bp) == 'table' and bp.Physics and bp.Physics.MotionType and bp.Defense
            and bp.BlueprintId and not string.find(bp.BlueprintId, '/') then
            table.insert(ids, bp.BlueprintId)
        end
    end
    table.sort(ids)

    local made, have, dummies, without = 0, 0, 0, {}
    for _, id in ids do
        local ok, unit = pcall(CreateUnit, id, 1, x, GetSurfaceHeight(x, z) + 40, z)
        if ok and unit then
            made = made + 1
            if type(unit[method]) == 'function' then
                have = have + 1
            elseif EntityCategoryContains(categories.DUMMYUNIT, unit) then
                -- FAF's DummyUnit does not go back to Unit, on purpose.
                dummies = dummies + 1
            elseif table.getn(without) < 20 then
                table.insert(without, id)
            end
            unit:Destroy()
        end
    end
    return made, have, dummies, table.concat(without, ' ')
end
