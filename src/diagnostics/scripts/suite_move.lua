-- Sends units to a place, all with one order. `ids` is one number or a text with several.
-- `at_once` takes their other orders away first.
return function(ids, x, y, z, at_once)
    local units = {}
    for id in string.gfind(ids, '%d+') do
        table.insert(units, GetEntityById(tonumber(id)))
    end
    if at_once then
        IssueClearCommands(units)
    end
    IssueMove(units, {x, y, z})
end
