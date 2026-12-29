-- How many passengers are on board, how many of them are in the layer Air for the engine and for the
-- scripts, and what each says.
local aboard, in_air, layers = 0, 0, {}
for _, unit in rawget(_G, '__aw_cargo') do
    if not unit:BeenDestroyed() and unit:GetParent() ~= unit then
        aboard = aboard + 1
        if unit:GetCurrentLayer() == 'Air' and unit.Layer == 'Air' then
            in_air = in_air + 1
        end
        table.insert(layers, tostring(unit:GetCurrentLayer()) .. '/' .. tostring(unit.Layer))
    end
end
return aboard, in_air, table.concat(layers, ' ')
