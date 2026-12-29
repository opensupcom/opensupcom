-- Makes so many tanks in one place, and a factory. Returns the factory's id and those of the tanks.
return function(count, x, y, z, factory_x, factory_z)
    local army = GetFocusArmy()
    local ids = {}
    for i = 1, count do
        local tank = CreateUnit('uel0201', army, x, y, z, 0, 0, 0)
        if not tank then return end
        ids[i] = tank:GetEntityId()
    end
    local factory = CreateUnit('ueb0101', army, factory_x, y, factory_z, 0, 0, 0)
    if not factory then return end
    return factory:GetEntityId(), unpack(ids)
end
