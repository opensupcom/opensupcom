-- The commander of each army, "ARMY_2=url0001 ", with "astray" if it or its brain is not at the mark of the
-- map with the army's name.
local out = ''
for _, brain in ArmyBrains do
    for _, unit in brain:GetListOfUnits(categories.COMMAND, false) do
        local at = unit:GetPosition()
        local mark = Scenario.MasterChain._MASTERCHAIN_.Markers[brain.Name].position
        local x, z = brain:GetArmyStartPos()
        out = out .. brain.Name .. '=' .. unit:GetUnitId()
        if VDist2(at[1], at[3], mark[1], mark[3]) > 10 or VDist2(x, z, mark[1], mark[3]) > 1 then
            out = out .. ' astray'
        end
        out = out .. ' '
    end
end
return out
