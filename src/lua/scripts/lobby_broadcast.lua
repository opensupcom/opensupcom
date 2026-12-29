-- Gives the lobby its own message one tick later, unless it is gone by then.
return function(comm, data)
    ForkThread(function()
        coroutine.yield(1)
        if comm and not rawget(comm, '__osc_destroyed') and comm.DataReceived then
            comm:DataReceived(data)
        end
    end)
end
