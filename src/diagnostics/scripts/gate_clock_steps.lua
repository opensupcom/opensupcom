-- Reads the clock so many times. Returns how many different values it gave, the smallest step between two
-- of them and the first value. Subtracted here, because numbers are floats in Lua.
return function(count)
    local times = {}
    for i = 1, count do times[i] = GetSystemTimeSeconds() end
    local distinct, step = 1, 0
    for i = 2, count do
        local passed = times[i] - times[i - 1]
        if passed > 0 then
            distinct = distinct + 1
            if step == 0 or passed < step then step = passed end
        end
    end
    return distinct, step, times[1]
end
