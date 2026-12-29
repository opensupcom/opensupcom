-- Selects the unit of another army. Returns how many are selected then, and whether the interface can read
-- its army, blueprint and health.
SelectUnits({__osc_foreign_unit})
local selected = GetSelectedUnits() or {}
local unit = selected[1]
local bp = unit and unit:GetBlueprint()
return table.getn(selected),
    unit and unit:GetArmy() ~= nil and bp and bp.BlueprintId and type(unit:GetHealth()) == 'number' and 1 or 0
