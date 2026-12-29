-- How many units GetArmyAvatars gives, and how many of them are not the player's.
local avatars, foreign = GetArmyAvatars(), 0
for _, unit in avatars do
    if unit:GetArmy() ~= GetFocusArmy() then foreign = foreign + 1 end
end
return table.getn(avatars), foreign
