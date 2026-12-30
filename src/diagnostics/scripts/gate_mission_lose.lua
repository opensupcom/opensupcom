-- A shot of an enemy that the player's commander does not survive, once it has arrived.
local by
for index in ListArmies() do
    if IsEnemy(1, index) then
        by = by or ArmyBrains[index]:GetListOfUnits(categories.ALLUNITS, false)[1]
    end
end
local commander = ScenarioInfo.PlayerCDR
Damage(by, by:GetPosition(), commander, commander:GetMaxHealth() * 100, 'Normal')
