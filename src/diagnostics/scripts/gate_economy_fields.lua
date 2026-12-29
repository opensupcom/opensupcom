-- How many of the fields of GetEconomyTotals that the interface reads are numbers, and which are not.
local totals = GetEconomyTotals()
local good, bad = 0, ''
for _, field in {'income', 'lastUseActual', 'lastUseRequested', 'maxStorage', 'stored', 'reclaimed'} do
    local entry = type(totals) == 'table' and totals[field]
    for _, resource in {'MASS', 'ENERGY'} do
        local value = type(entry) == 'table' and entry[resource] or nil
        if type(value) == 'number' then
            good = good + 1
        else
            bad = bad .. ' ' .. field .. '.' .. resource .. '=' .. tostring(value)
        end
    end
end
return good, bad
