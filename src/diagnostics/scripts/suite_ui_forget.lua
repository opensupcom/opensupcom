-- Destroys the controls that these globals hold, and clears the globals.
return function(...)
    for i = 1, arg.n do
        local control = rawget(_G, arg[i])
        if control then
            control:Destroy()
            rawset(_G, arg[i], nil)
        end
    end
end
