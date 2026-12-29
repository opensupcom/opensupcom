-- Whose place on the map each of the four armies has: "1 2 3 4 " for its own. "astray" if a commander or a
-- brain is somewhere else than its mark.
local map = setmetatable({}, {__index = _G})
doscript('/lua/dataInit.lua', map)
doscript(ScenarioInfo.save, map)
local shipped, now = map.Scenario.MasterChain._MASTERCHAIN_.Markers, Scenario.MasterChain._MASTERCHAIN_.Markers
local out = ''
for i = 1, 4 do
    local at, place = now['ARMY_' .. i].position, 'nowhere'
    for j = 1, 4 do
        local mark = shipped['ARMY_' .. j].position
        if VDist2(at[1], at[3], mark[1], mark[3]) < 1 then place = j end
    end
    local x, z = ArmyBrains[i]:GetArmyStartPos()
    local unit = ArmyBrains[i]:GetListOfUnits(categories.COMMAND, false)[1]
    local stands = unit and unit:GetPosition() or {0, 0, 0}
    if VDist2(x, z, at[1], at[3]) > 1 or VDist2(stands[1], stands[3], at[1], at[3]) > 10 then place = 'astray' end
    out = out .. place .. ' '
end
return out
