-- The least health that any of the generators has, without the one in the middle; -1 if none is left.
local lowest
for i, unit in __osc_dw do
    if i ~= 5 and not unit:BeenDestroyed() then
        lowest = math.min(lowest or unit:GetHealth(), unit:GetHealth())
    end
end
return lowest or -1
