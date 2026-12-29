-- One of the three answers of GetUnitCommandData for the units "1 2 3": 1 orders, 2 toggles, 3 the units
-- that can be built.
return function(ids, which)
    local units = {}
    for id in string.gfind(ids, '%d+') do table.insert(units, GetUnitById(id)) end
    local answers = {GetUnitCommandData(units)}
    if which == 3 then return table.concat(EntityCategoryGetUnitList(answers[3]), ' ') end
    return table.concat(answers[which], ' ')
end
