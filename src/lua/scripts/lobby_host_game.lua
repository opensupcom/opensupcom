-- Tells the lobby one tick later that its game is hosted, as HostGame() of the original does.
-- coroutine.yield and not WaitTicks: FAF's own waits for the simulation, and the menu has none.
ForkThread(function()
    coroutine.yield(1)
    local comm = rawget(_G, '__osc_pending_host_comm')
    local name = rawget(_G, '__osc_pending_host_name') or 'Player'
    local LobbyComm = import('/lua/ui/lobby/lobbyComm.lua')
    if LobbyComm and LobbyComm.quietTimeout == nil then
        LobbyComm.quietTimeout = 30000
    end
    rawset(_G, '__osc_pending_host_comm', nil)
    rawset(_G, '__osc_pending_host_name', nil)
    if comm and comm.Hosting then
        comm:Hosting()
        rawset(_G, '__osc_lobby_hosting_callback_fired', true)
    end
    -- FAF's lobby, which has HostUtils, builds its window in ConnectionToHostEstablished. Retail's
    -- does it in Hosting; called for the host, the other one would put a second, empty lobby on top
    -- and the host twice into the list.
    if rawget(_G, 'HostUtils') ~= nil and comm and comm.ConnectionToHostEstablished then
        comm:ConnectionToHostEstablished(1, name, 1)
        rawset(_G, '__osc_lobby_connection_callback_fired', true)
    end
end)
