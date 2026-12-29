-- Where the marks of a tank's treads are, to the right and ahead of its middle, a line for each.
return function(id)
    local out = {}
    for _, mark in GetEntityById(id):GetBlueprint().Display.MovementEffects.Land.Treads.TreadMarks do
        table.insert(out, mark.TreadOffset[1] .. ' ' .. mark.TreadOffset[3])
    end
    return table.concat(out, '\n')
end
