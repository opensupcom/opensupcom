-- Notes the four lists that OnSelectionChanged gets (old, new, added, removed) as "a|ab|b||", with a letter
-- for each of these units, and calls the shipped one.
return function(a, b, c)
    local gamemain = import('/lua/ui/game/gamemain.lua')
    local shipped = gamemain.OnSelectionChanged
    local names = {[GetUnitById(a)] = 'a', [GetUnitById(b)] = 'b', [GetUnitById(c)] = 'c'}
    rawset(_G, '__live_lists', {shipped = shipped, n = 0})
    gamemain.OnSelectionChanged = function(old, new, added, removed)
        __live_lists.n = __live_lists.n + 1
        local text = ''
        for _, list in {old, new, added, removed} do
            for _, unit in list do text = text .. (names[unit] or '?') end
            text = text .. '|'
        end
        __live_lists.text = text
        return shipped(old, new, added, removed)
    end
end
