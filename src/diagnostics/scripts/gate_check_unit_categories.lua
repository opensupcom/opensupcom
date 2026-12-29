-- Whether a unit's id is a category that has this unit only, for one unit in 25: how many were asked, and
-- behind the bar the first for which it is not so.
local hand = __osc_by_hand
local bad, count = '', 0
for i, id in hand.units do
    if math.mod(i, 25) == 1 then
        count = count + 1
        if (hand.listed(categories[id]) ~= id or hand.listed(ParseEntityCategory(id)) ~= id) and bad == '' then
            bad = id
        end
    end
end
return count .. ' ids|' .. bad
