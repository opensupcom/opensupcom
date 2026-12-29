-- Writes to a unit's self.Sync as Buff.lua does. Its metatable has to keep a copy in UnitData and, for the
-- watched army only, to put it into Sync.UnitData. Returns the unit's id.
local unit = CreateUnit('uel0201', GetFocusArmy(), 100, 25, 100, 0, 0, 0)
__osc_b1_unit = unit
if not unit then return end
local id = unit:GetEntityId()
__osc_b1_id = id
assert(type(unit.Sync) == 'table', 'OnPreCreate must build self.Sync')
assert(getmetatable(unit.Sync) ~= nil, 'self.Sync must carry SyncMeta')

unit.Sync.Buffs = { OscProbe = 11 }

assert(UnitData[id], 'SyncMeta must fill sim UnitData')
assert(UnitData[id].Data.Buffs.OscProbe == 11, 'sim UnitData[id].Data[key] must hold the value')
assert(Sync.UnitData[id], 'focus-army write must mirror into Sync.UnitData')
assert(Sync.UnitData[id].Buffs.OscProbe == 11, 'Sync.UnitData[id][key] must hold the value')
return id
