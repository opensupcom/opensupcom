-- How long the game's wait functions wait, measured on the sim clock. The count n handed to the
-- engine resumes the thread max(1, n - 1) ticks later, and zero in the same tick. WaitSeconds
-- is a script and the two games write it differently, so its count is read from the script
-- itself.
gate.want = 10
ForkThread(function()
    WaitTicks(1)
    local function took(wait, arg)
        local start = GetGameTick()
        wait(arg)
        return GetGameTick() - start
    end
    local function want(n)
        if n < 1 then return 0 end
        return math.max(1, math.floor(n) - 1)
    end
    for _, n in { 0, 1, 2, 3, 7, 11 } do
        local ticks = took(WaitTicks, n)
        gate.row(ticks == want(n),
            'WaitTicks(' .. n .. ') took ' .. ticks .. ' ticks, want ' .. want(n))
    end
    local engine = WaitTicks
    for _, s in { 0.1, 0.5, 1, 2 } do
        local asked
        WaitTicks = function(n) asked = n end
        WaitSeconds(s)
        WaitTicks = engine
        local ticks = took(WaitSeconds, s)
        gate.row(ticks == want(asked), 'WaitSeconds(' .. s .. ') asks for ' ..
            asked .. ' and took ' .. ticks .. ' ticks, want ' .. want(asked))
    end
    gate.done()
end)
