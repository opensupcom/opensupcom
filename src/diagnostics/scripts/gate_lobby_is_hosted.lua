-- Whether the lobby is there and hosts. FAF's is told of a connection (ConnectionToHostEstablished),
-- vanilla's must not be.
local is_faf = rawget(_G, 'HostUtils') ~= nil
return rawget(_G, '__osc_lobby_hosting_callback_fired') == true
    and (rawget(_G, '__osc_lobby_connection_callback_fired') == true or not is_faf)
    and rawget(_G, '__osc_pending_host_comm') == nil
    and GetNumRootFrames() >= __osc_lobby_flow_before_count
