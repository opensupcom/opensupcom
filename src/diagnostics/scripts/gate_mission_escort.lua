-- The escort that a player sends with the trucks of the first mission: shoots whatever is their enemy and
-- comes near one of them. Returns how many that were.
local shooter = ArmyBrains[1]:GetListOfUnits(categories.ALLUNITS, false)[1]
local shot, near = 0, 100
for _, truck in ScenarioInfo.Trucks do
    if not truck:BeenDestroyed() and not truck:IsDead() then
        local at = truck:GetPosition()
        for _, unit in GetUnitsInRect(Rect(at[1] - near, at[3] - near, at[1] + near, at[3] + near)) or {} do
            if IsEnemy(unit:GetArmy(), truck:GetArmy()) and not unit:IsDead() then
                Damage(shooter, unit:GetPosition(), unit, unit:GetMaxHealth() * 100, 'Normal')
                shot = shot + 1
            end
        end
    end
end
return shot
