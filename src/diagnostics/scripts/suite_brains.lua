-- For the log: what each brain has of FAF's functions, a line for each, and the names of the armies
-- in three places.
local lines = {}
for i, brain in ArmyBrains do
    table.insert(lines, string.format(
        '%d t=%s mt=%s AddUnitStat=%s OnCreateHuman=%s OnCreateAI=%s BrainType=%s',
        i, type(brain), tostring(getmetatable(brain)), type(brain.AddUnitStat),
        type(brain.OnCreateHuman), type(brain.OnCreateAI), tostring(brain.BrainType)))
end

local function keys(list)
    local names = {}
    for name in list do table.insert(names, name) end
    return table.concat(names, ' ')
end
local armies = {}
for i, name in ListArmies() do table.insert(armies, i .. '=' .. tostring(name)) end
table.insert(lines, 'ListArmies: ' .. table.concat(armies, ' '))
table.insert(lines, 'ArmySetup: ' .. keys(ScenarioInfo.ArmySetup))
table.insert(lines, 'Scenario.Armies: ' .. keys(Scenario and Scenario.Armies or {}))
return table.concat(lines, '\n')
