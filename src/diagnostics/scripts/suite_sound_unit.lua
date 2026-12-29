-- The first unit whose blueprint has sounds, in __osc_usound_unit. Returns its number, or -1, and
-- its sounds in the order of names, a line for each: name, bank and cue with tabs between them.
local function is_sound(entry)
    return type(entry) == 'table' and entry.Bank and entry.Cue
end

local function find()
    for _, brain in ArmyBrains do
        for _, unit in brain:GetListOfUnits(categories.ALLUNITS, false) do
            for _, entry in unit:GetBlueprint().Audio or {} do
                if is_sound(entry) then
                    return unit
                end
            end
        end
    end
end

local unit = find()
if not unit then
    return -1, ''
end
__osc_usound_unit = unit
local sounds = {}
for name, entry in unit:GetBlueprint().Audio do
    if is_sound(entry) and type(entry.Bank) == 'string' and type(entry.Cue) == 'string' then
        table.insert(sounds, name .. '\t' .. entry.Bank .. '\t' .. entry.Cue)
    end
end
table.sort(sounds)
return unit:GetEntityId(), table.concat(sounds, '\n')
