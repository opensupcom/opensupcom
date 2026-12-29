-- Shows a place to one army for 2 s, by the shipped VizMarker, and keeps it in a global of that name.
return function(name, army, x, z)
    local VizMarker = import('/lua/sim/vizmarker.lua').VizMarker
    rawset(_G, name, VizMarker({
        X = x, Z = z, Radius = 20, LifeTime = 2, Army = army, Omni = false, WaterVision = false,
    }))
    return rawget(_G, name) ~= nil
end
