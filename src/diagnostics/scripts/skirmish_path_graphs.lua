-- How the path markers are spread over graphs: the scripts look for the end of a way only in the graph
-- where it begins.
local function size(list)
    local count = 0
    for _ in pairs(list) do
        count = count + 1
    end
    return count
end

return function()
    local attack = import('/lua/ai/aiattackutilities.lua')
    local ai = import('/lua/ai/aiutilities.lua')
    local markers = {}
    for _, kind in ipairs({'Land Path Node', 'Water Path Node', 'Air Path Node', 'Amphibious Path Node'}) do
        local all, joined = 0, 0
        for _, marker in pairs(ai.AIGetMarkerLocationsEx(nil, kind) or {}) do
            all = all + 1
            if marker.adjacentTo then
                joined = joined + 1
            end
        end
        table.insert(markers, string.format('%s:%d(adj=%d)', kind, all, joined))
    end
    local graphs = ''
    for layer, by_name in pairs(attack.GetPathGraphs()) do
        for name, nodes in pairs(by_name) do
            graphs = graphs .. string.format('%s/%s=%d ', layer, tostring(name), size(nodes))
        end
    end
    return 'markers[' .. table.concat(markers, ' ') .. '] graphs[' .. graphs .. ']'
end
