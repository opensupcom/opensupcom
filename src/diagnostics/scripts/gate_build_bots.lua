-- The drones of a Cybran builder. SpawnBuildBots puts them into BuildEffectsBag, and when the building is
-- done StopBuildingEffects empties the bag, which has to destroy them. True if all of it holds.
local army = GetFocusArmy()
local builder = CreateUnit('url0105', army, 140, 25, 140, 0, 0, 0)
local target = CreateUnit('urb1101', army, 150, 25, 150, 0, 0, 0)
if not builder or not target then return false end
local SpawnBuildBots = import('/lua/EffectUtilities.lua').SpawnBuildBots

local bag = TrashBag()
local made = SpawnBuildBots(builder, target, 3, bag)
assert(type(made) == 'table' and table.getn(made) == 3,
    'SpawnBuildBots must return 3 bots, got ' .. tostring(made and table.getn(made)))
-- The bag is weak, so somebody else has to hold them.
local held = 0
for key in bag do
    if type(key) == 'number' then held = held + 1 end
end
assert(held >= 3, 'BuildEffectsBag must hold the 3 bots, holds ' .. held)
bag:Destroy()
for i, bot in made do
    assert(bot:BeenDestroyed(), 'bot ' .. i .. ' survived BuildEffectsBag:Destroy() — this is the leak')
end

-- And as the game does it, with a thread as the first entry of the bag. If that one's Destroy raised an
-- error, the others would never be destroyed.
bag = TrashBag()
bag:Add(builder:ForkThread(function() WaitSeconds(30) end))
made = SpawnBuildBots(builder, target, 3, bag)
assert(table.getn(made) == 3, 'second spawn must make 3')
local ran, why = pcall(function() bag:Destroy() end)
assert(ran, 'BuildEffectsBag:Destroy() raised with a thread in the bag: ' .. tostring(why))
for i, bot in made do
    assert(bot:BeenDestroyed(),
        'bot ' .. i .. ' survived when a forked thread shared the bag — this is the game path')
end

builder:Destroy()
target:Destroy()
return true
