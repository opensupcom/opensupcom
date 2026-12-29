-- How many units GetCargo gives, how many of them have GetVeterancyValue, and what each has.
local aboard, have, said = 0, 0, {}
for _, unit in rawget(_G, '__osc_cv_tr'):GetCargo() or {} do
    aboard = aboard + 1
    if type(unit.GetVeterancyValue) == 'function' then
        have = have + 1
    end
    table.insert(said, tostring(unit.UnitId) .. ':' .. type(unit)
        .. ':vet=' .. type(unit.GetVeterancyValue)
        .. ':mass=' .. type(unit.GetTotalMassCost)
        .. ':frac=' .. type(unit.GetFractionComplete))
end
return aboard, have, table.concat(said, ' ')
