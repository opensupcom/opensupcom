-- The first place that is not under water, or 0, 0.
for gx = 3, 24 do
    for gz = 3, 24 do
        local x, z = gx * 32, gz * 32
        if GetSurfaceHeight(x, z) - GetTerrainHeight(x, z) < 0.01 then
            return x, z
        end
    end
end
return 0, 0
