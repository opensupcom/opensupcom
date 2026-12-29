-- The hits on each building as text, the least and the most damage of the explosion's type that one of them
-- took, and the largest difference between the health lost and the sum of all hits. For each building,
-- because an average would hide one that has lost nothing.
local text, least, most, worst = '', nil, nil, 0
for i = 1, 3 do
    local hits, building = __osc_dn[i], __osc_vic[i]
    local health = building and not building:BeenDestroyed() and building:GetHealth() or 0
    local lost = __osc_hp0[i] - health
    text = text .. ' [' .. i .. ']='
    if table.getn(hits.log) == 0 then text = text .. 'NONE' end
    for _, hit in hits.log do text = text .. hit .. ' ' end
    text = text .. string.format('(%s total %.1f, all %.1f, hpDelta %.1f)', __osc_dntype, hits.nuke, hits.all, lost)
    least = math.min(least or hits.nuke, hits.nuke)
    most = math.max(most or hits.nuke, hits.nuke)
    worst = math.max(worst, math.abs(lost - hits.all))
end
return text, least, most, worst
