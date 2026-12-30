-- How many engineers of the third mission are to build an experimental each, and how many
-- different ones are under construction.
local begun, count = {}, 0
for _, engineer in ScenarioInfo.ExperimentalEngineers do
    local bomber = engineer:GetUnitBeingBuilt()
    if bomber and not begun[bomber] and bomber:IsBeingBuilt() and
            EntityCategoryContains(categories.EXPERIMENTAL, bomber) then
        begun[bomber] = true
        count = count + 1
    end
end
return table.getn(ScenarioInfo.ExperimentalEngineers), count
