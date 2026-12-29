-- A commander, three generators in a row beside it and three tanks in a row on the other axis, all of the
-- player's army. True if they are there.
return function(x, z)
    local army = GetFocusArmy()
    __osc_acu = CreateUnit('uel0001', army, x, GetSurfaceHeight(x, z), z)
    __osc_vic, __osc_mob = {}, {}
    for i = 1, 3 do
        local at = x + i * 5
        __osc_vic[i] = CreateUnit('ueb1301', army, at, GetSurfaceHeight(at, z), z)
    end
    for i = 1, 3 do
        local at = z + i * 5
        __osc_mob[i] = CreateUnit('uel0201', army, x, GetSurfaceHeight(x, at), at)
    end
    return __osc_acu and __osc_vic[3] and __osc_mob[3] and true or false
end
