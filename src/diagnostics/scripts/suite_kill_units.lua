-- Kills the units of the list that the global `name` holds.
return function(name)
    for _, unit in rawget(_G, name) do
        if not unit:BeenDestroyed() then
            unit:Kill()
        end
    end
end
