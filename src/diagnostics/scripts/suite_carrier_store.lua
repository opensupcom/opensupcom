-- Makes `count` aircraft beside a carrier and puts each into its storage. Returns whether there was
-- room before, how many it took and how many not, how many are inside, whether there is room now,
-- and the last error.
return function(carrier_id, count, x)
    local carrier = GetEntityById(carrier_id)
    local room_before = carrier:TransportHasAvailableStorage()
    local stored, refused, why = 0, 0, ''
    for i = 1, count do
        local at_x = x + i * 2
        local unit = CreateUnit('uea0101', 1, at_x, GetSurfaceHeight(at_x, 112), 112)
        local ok, message = pcall(function() carrier:AddUnitToStorage(unit) end)
        if ok then
            stored = stored + 1
        else
            refused = refused + 1
            why = tostring(message)
        end
    end
    return room_before, stored, refused, table.getn(carrier:GetCargo()),
        carrier:TransportHasAvailableStorage(), why
end
