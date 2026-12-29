-- The economy as the AI's own conditions see it, averaged over a while. A window of nothing but
-- noughts gives NaN, and every comparison with that is false.
return function(army)
    local seen = ArmyBrains[army].EconomyOverTimeCurrent
    if not seen then
        return 'nil'
    end
    local mass, energy = seen.MassEfficiencyOverTime, seen.EnergyEfficiencyOverTime
    local nan = (mass ~= mass and 'M' or '') .. (energy ~= energy and 'E' or '')
    return string.format('%.2f %.2f %.2f %.2f NaN=%s', seen.MassIncome or -1, seen.EnergyIncome or -1,
        mass or -1, energy or -1, nan == '' and 'no' or nan)
end
