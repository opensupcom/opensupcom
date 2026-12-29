-- Which script bit a toggle of the unit is, found by switching it and back; -1 if none changes. From then on
-- the unit's OscCalls names what its script hears of its bits.
return function(id, cap)
    local unit = GetEntityById(id)
    unit.OscCalls = ''
    for _, name in {'OnScriptBitSet', 'OnScriptBitClear'} do
        local event, shipped = name, unit[name]
        unit[name] = function(self, bit)
            self.OscCalls = self.OscCalls .. event .. bit .. ' '
            return shipped(self, bit)
        end
    end
    local before, found = {}, -1
    for i = 0, 8 do before[i] = unit:GetScriptBit(i) end
    unit:ToggleScriptBit(cap)
    for i = 0, 8 do
        if unit:GetScriptBit(i) ~= before[i] then found = i end
    end
    unit:ToggleScriptBit(cap)
    return found
end
