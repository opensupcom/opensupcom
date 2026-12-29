-- Compares every category string of the blueprints with our own reading of it: how many there are, how many
-- have a name that no blueprint has, and behind the bar the first that is read in another way.
local hand = __osc_by_hand
local seen, total, odd, bad = {}, 0, 0, ''
for _, id in hand.units do
    hand.each_text(__blueprints[id], function(text)
        if seen[text] then return end
        seen[text] = true
        total = total + 1
        if hand.is_odd(text) then odd = odd + 1 end
        if hand.listed(ParseEntityCategory(text)) ~= hand.read(text) and bad == '' then
            bad = "'" .. text .. "'"
        end
    end)
end
return total .. ' strings, ' .. odd .. ' with a name no blueprint has|' .. bad
