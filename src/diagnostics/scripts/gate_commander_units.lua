-- What UEF's commander may build from the start, by name, or with `upgraded` what it may build only after
-- an upgrade. By the two categories that UEL0001_script.lua restricts.
return function(upgraded)
    local gated = categories.UEF * (categories.BUILTBYTIER2COMMANDER + categories.BUILTBYTIER3COMMANDER)
    local wanted = upgraded and gated or categories.BUILTBYCOMMANDER * categories.UEF - gated
    local out = {}
    for _, id in EntityCategoryGetUnitList(wanted) do table.insert(out, id) end
    table.sort(out)
    return table.concat(out, ',')
end
