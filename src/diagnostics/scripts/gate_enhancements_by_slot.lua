-- How many enhancements each slot of the commander has: "Back=3,LCH=2,RCH=4".
local enhancements = rawget(_G, '__osc_acu_ui'):GetBlueprint().Enhancements
local out = {}
for slot in (enhancements and enhancements.Slots) or {} do
    local count = 0
    for name, entry in enhancements do
        if type(entry) == 'table' and entry.Slot == slot and not string.find(name, 'Remove') then
            count = count + 1
        end
    end
    table.insert(out, slot .. '=' .. count)
end
table.sort(out)
return table.concat(out, ',')
