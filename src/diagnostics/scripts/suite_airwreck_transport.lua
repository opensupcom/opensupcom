-- A transport in the air that takes three units on board, and three more of the same kind that stay
-- on the ground: __aw_tr, __aw_cargo and __aw_ctl. By their categories and in the order of names, so
-- that it is the same every time. Not by Class1Capacity, which only FAF has.
return function(x, z)
    local transports, passengers = {}, {}
    for _, bp in __blueprints do
        if type(bp) == 'table' and bp.Physics and bp.Wreckage and bp.Wreckage.Blueprint then
            local goes = bp.Physics.MotionType
            if goes == 'RULEUMT_Air' and bp.Transport and bp.Transport.AirClass then
                table.insert(transports, bp.BlueprintId)
            elseif goes == 'RULEUMT_Land' and (bp.Transport == nil
                    or bp.Transport.TransportClass == nil
                    or bp.Transport.TransportClass == 1) then
                table.insert(passengers, bp.BlueprintId)
            end
        end
    end
    table.sort(transports)
    table.sort(passengers)
    if not transports[1] then error('no air transport blueprint found') end
    if not passengers[1] then error('no land cargo blueprint found') end

    local ground = GetTerrainHeight(x, z)
    local transport = CreateUnitHPR(transports[1], 1, x, ground + 25, z, 0, 0, 0)
    if not transport then error('transport creation failed') end

    local function three(first_x, step, at_z)
        local units = {}
        for i = 1, 3 do
            local unit = CreateUnitHPR(passengers[1], 1, first_x + i * step, ground, at_z, 0, 0, 0)
            if unit then table.insert(units, unit) end
        end
        return units
    end
    local cargo = three(x, 3, z + 3)
    IssueTransportLoad(cargo, transport)
    rawset(_G, '__aw_ctl', three(x, -4, z - 6))
    rawset(_G, '__aw_tr', transport)
    rawset(_G, '__aw_cargo', cargo)
end
