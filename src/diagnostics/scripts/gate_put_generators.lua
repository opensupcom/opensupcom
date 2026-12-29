-- Puts nine generators of the first tier in a square. True if all of them are there.
return function(x, z)
    __osc_dw = {}
    local made = 0
    for i = 0, 8 do
        local at_x = x + (math.mod(i, 3) - 1) * 6
        local at_z = z + (math.floor(i / 3) - 1) * 6
        __osc_dw[i + 1] = CreateUnit('ueb1301', GetFocusArmy(), at_x, GetSurfaceHeight(at_x, at_z), at_z)
        if __osc_dw[i + 1] then made = made + 1 end
    end
    return made == 9
end
