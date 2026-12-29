-- Takes every headquarters from the brain of the support factory, and returns how many are left.
local brain = __osc_br_sup:GetAIBrain()
if type(brain.AddHQ) ~= 'function' or type(brain.RemoveHQ) ~= 'function' or type(brain.CountHQs) ~= 'function' then
    return 'NOHQ'
end
-- From the blueprint, because FAF fills unit.factionCategory only with mods.
local faction = __osc_br_sup.Blueprint.FactionCategory
local left = 0
for _, layer in {'LAND', 'AIR', 'NAVAL'} do
    for _, tech in {'TECH2', 'TECH3'} do
        for i = 1, 64 do
            if brain:CountHQs(faction, layer, tech) <= 0 then break end
            brain:RemoveHQ(faction, layer, tech)
        end
        left = left + brain:CountHQs(faction, layer, tech)
    end
end
return left
