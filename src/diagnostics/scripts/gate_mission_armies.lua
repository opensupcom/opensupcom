-- The interface's armies in one line each: name, person or computer.
local out = ''
for _, army in GetArmiesTable().armiesTable do
    out = out .. army.name .. (army.human and '=person ' or army.civilian and '=civilian ' or '=computer ')
end
return out
