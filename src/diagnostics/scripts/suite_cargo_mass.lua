-- Lets the transport's script add up what its cargo is worth. FAF has had two functions for that,
-- SaveCargoMass and KillCargo; the second kills what it counts, so it gets a transport of its own.
-- Returns whether there is the first and the second, which one was called, whether it ended well,
-- the mass, over how many passengers, and its error.
local transport, transport2 = rawget(_G, '__osc_cv_tr'), rawget(_G, '__osc_cv_tr2')
local saves = type(transport.SaveCargoMass) == 'function'
local kills = type(transport.KillCargo) == 'function'

local function passengers(of)
    return table.getn(of:GetCargo() or {})
end

if saves then
    transport.cargoMass = nil
    local ok, why = pcall(function() transport:SaveCargoMass() end)
    return saves, kills, 'SaveCargoMass', ok, transport.cargoMass or -1, passengers(transport), tostring(why)
elseif kills and transport2 then
    local count = passengers(transport2)
    -- With its third argument, `recursive`, it returns the number.
    local ok, mass = pcall(function() return transport2:KillCargo(nil, nil, true) end)
    if ok then
        return saves, kills, 'KillCargo', ok, tonumber(mass) or -1, count, 'none'
    end
    return saves, kills, 'KillCargo', ok, -1, count, tostring(mass)
end
return saves, kills, 'none', false, -1, 0, 'not called'
