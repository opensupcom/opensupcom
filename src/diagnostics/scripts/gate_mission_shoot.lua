-- Shoots once, with more than enough, at all that an objective has marked: damage as a weapon
-- does it, and no call that kills. Returns how many of them were alive.
return function(objective)
    local alive = 0
    local shooter = ArmyBrains[1]:GetListOfUnits(categories.ALLUNITS, false)[1]
    for _, unit in ScenarioInfo[objective].IconOverrides do
        if not unit:BeenDestroyed() and not unit:IsDead() then
            alive = alive + 1
            Damage(shooter, unit:GetPosition(), unit, unit:GetMaxHealth() * 100, 'Normal')
        end
    end
    return alive
end
