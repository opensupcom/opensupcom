-- Hits every commander a little. DoTakeDamage asks the brain for a voice, so it fails if the brain has not
-- its class. Returns how many failed, and of how many.
local bad, tested = 0, 0
for _, brain in ArmyBrains do
    for _, unit in brain:GetListOfUnits(categories.COMMAND, false) do
        tested = tested + 1
        local own = unit:GetAIBrain()
        if not own or own.OnPlayCommanderUnderAttackVO == nil
           or not pcall(unit.DoTakeDamage, unit, nil, 1, Vector(0, 0, 0), 'Normal') then
            bad = bad + 1
        end
    end
end
return bad, tested
