-- The key actions of the game whose command begins with that word, a line for each: name, tab, command. In
-- any case, because FAF writes one as Ui_SelectByCategory.
return function(verb)
    local found = {}
    for name, entry in import('/lua/keymap/keyactions.lua').keyActions do
        if entry.action and string.find(string.lower(entry.action), '^' .. verb .. '%s') then
            table.insert(found, name .. '\t' .. entry.action)
        end
    end
    table.sort(found)
    return table.concat(found, '\n')
end
