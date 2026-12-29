-- Makes a factory at a height of our own, because outside of the map there is no ground. Returns the four
-- edges of its skirt and the size of the map.
return function(x, y, z)
    __osc_fl_e = CreateUnit('ueb0101', 1, x, y, z, 0, 0, 0)
    if not __osc_fl_e then return end
    local x0, z0, x1, z1 = __osc_fl_e:GetSkirtRect()
    return x0, z0, x1, z1, ScenarioInfo.size[1], ScenarioInfo.size[2]
end
