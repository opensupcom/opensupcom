-- Where a building may stand, land, water and sea bed, by its blueprint; and how many buildings
-- say nothing about it.
return function(blueprint)
    local function where()
        local bp = __blueprints[blueprint]
        if not bp or not bp.Physics then return 'nobp' end
        local caps = bp.Physics.BuildOnLayerCaps
        if not caps then return 'absent(engine default: Land)' end
        return tostring(caps.LAYER_Land) .. '/' .. tostring(caps.LAYER_Water)
            .. '/' .. tostring(caps.LAYER_Seabed)
    end

    local buildings, silent = 0, 0
    for _, bp in __blueprints do
        local physics = bp.Physics
        if physics and physics.MotionType == 'RULEUMT_None' then
            buildings = buildings + 1
            if not physics.BuildOnLayerCaps then
                silent = silent + 1
            end
        end
    end
    return where(), silent .. ' of ' .. buildings
end
