-- Kills the commanders of every army from this one on.
return function(first)
    for army, brain in ArmyBrains do
        if army >= first then
            for _, unit in brain:GetListOfUnits(categories.COMMAND, false) do unit:Kill() end
        end
    end
end
