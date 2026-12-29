-- Aircraft high up over land and over deep water, at up to three places of each. They are kept in
-- __aw_units. Returns how many there are, how many places of both kinds, and for each aircraft its
-- layer by the engine and by the scripts, and how far it is built.
local land, water = {}, {}
for gx = 3, 24 do
    for gz = 3, 24 do
        local x, z = gx * 32, gz * 32
        local depth = GetSurfaceHeight(x, z) - GetTerrainHeight(x, z)
        if depth > 6 then
            if table.getn(water) < 3 then table.insert(water, {x, z}) end
        elseif depth < 0.01 then
            if table.getn(land) < 3 then table.insert(land, {x, z}) end
        end
    end
end
local sites = {}
for _, place in land do table.insert(sites, place) end
for _, place in water do table.insert(sites, place) end

local made, layers = {}, {}
for i, id in rawget(_G, '__aw_spawn') do
    local site = sites[math.mod(i - 1, table.getn(sites)) + 1]
    if site then
        local x, z = site[1], site[2]
        local unit = CreateUnitHPR(id, 1, x, GetSurfaceHeight(x, z) + 30, z, 0, 0, 0)
        if unit then
            table.insert(made, unit)
            table.insert(layers, tostring(unit:GetCurrentLayer()) .. '/' .. tostring(unit.Layer)
                .. '/' .. tostring(unit:GetFractionComplete()))
        end
    end
end
rawset(_G, '__aw_units', made)
return table.getn(made), table.getn(land), table.getn(water), table.concat(layers, ' ')
