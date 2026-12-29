-- Counts the beats of the interface from now on, in a global of that name.
return function(name)
    rawset(_G, name, 0)
    import('/lua/ui/game/gamemain.lua').AddBeatFunction(function()
        rawset(_G, name, rawget(_G, name) + 1)
    end, false)
end
