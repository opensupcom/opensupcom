-- The options of the picture with which a new player does not begin at the most that they offer. "" if
-- there are none. Not of them: Bloom, which is a matter of taste and begins off, as in the original.
local logic = import('/lua/options/optionslogic.lua')
local below = {}
for _, key in {'fidelity', 'shadow_quality', 'shadow_resolution', 'shadow_render_distance', 'level_of_detail',
               'render_skydome', 'texture_level'} do
    local item = logic.FindOptionItem(key)
    if item then
        -- Texture Detail counts the levels that are left out.
        local sign = 1
        if key == 'texture_level' then
            sign = -1
        end
        local best = item.custom.max or item.default
        for _, state in ipairs(item.custom.states or {}) do
            best = sign * math.max(sign * best, sign * state.key)
        end
        if item.default ~= best then
            table.insert(below, key .. ' ' .. tostring(item.default))
        end
    end
end
return table.concat(below, ', ')
