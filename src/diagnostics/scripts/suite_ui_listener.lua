-- Lets a control write down what it hears: a letter for each event at the end of the global `log`.
-- `letters` says which, as in 'ButtonPress=M KeyDown=K'. `uses_it` is what HandleEvent returns, or
-- the name of a global that holds it.
return function(name, log, letters, uses_it)
    local letter_of = {}
    for event, letter in string.gfind(letters, '(%w+)=(%w)') do
        letter_of[event] = letter
    end
    rawset(_G, log, '')
    rawget(_G, name).HandleEvent = function(self, event)
        local letter = letter_of[event.Type]
        if letter then
            rawset(_G, log, rawget(_G, log) .. letter)
        end
        if type(uses_it) == 'string' then
            return rawget(_G, uses_it)
        end
        return uses_it
    end
end
