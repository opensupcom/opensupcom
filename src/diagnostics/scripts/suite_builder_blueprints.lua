-- What the blueprints of the units say about building: how many units there are, how many have no
-- BuildableCategory, how many of these have no BuildRate and how many have one, and how many units
-- have RULEUCC_Build.
local units, no_category, no_rate, only_rate, command = 0, 0, 0, 0, 0
for _, bp in __blueprints do
    if type(bp) == 'table' and bp.Physics and bp.Physics.MotionType and bp.Defense
        and bp.BlueprintId and not string.find(bp.BlueprintId, '/') then
        units = units + 1
        local economy = bp.Economy or {}
        if not economy.BuildableCategory then
            no_category = no_category + 1
            if (economy.BuildRate or 0) > 0 then
                only_rate = only_rate + 1
            else
                no_rate = no_rate + 1
            end
        end
        local caps = bp.General and bp.General.CommandCaps
        if caps and caps.RULEUCC_Build then
            command = command + 1
        end
    end
end
return units, no_category, no_rate, only_rate, command
