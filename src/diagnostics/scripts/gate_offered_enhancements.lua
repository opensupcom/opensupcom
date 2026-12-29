-- What the panel of construction.lua offers the commander, for each slot: every enhancement that is not
-- there yet and that EnhanceCommon does not restrict.
local unit = rawget(_G, '__osc_acu_ui')
if not unit then return '<no unit>' end
local EnhanceCommon = import('/lua/enhancementcommon.lua')
local enhancements = unit:GetBlueprint().Enhancements
if not enhancements or not enhancements.Slots then return '' end
local restricted = EnhanceCommon.GetRestricted() or {}
local existing = EnhanceCommon.GetEnhancements(unit:GetEntityId())
local out = {}
for slot in enhancements.Slots do
    for name, entry in enhancements do
        if type(entry) == 'table' and entry.Slot == slot and not restricted[name]
           and not string.find(name, 'Remove') and existing[slot] ~= name then
            table.insert(out, slot .. ':' .. name)
        end
    end
end
table.sort(out)
return table.concat(out, ',')
