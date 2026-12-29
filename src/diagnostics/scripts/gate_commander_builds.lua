-- What a commander can build by CanBuild, beside what its category strings say, less those that the upgrades
-- it has not got would add. Returns how many units CanBuild allows, which of them the strings do not name,
-- which of those named it leaves out, whether the commander can build the land factory of the second tier,
-- and whether that one's blueprint says that a commander builds it.
return function(id)
    local hand = __osc_by_hand
    local commander, bp = GetEntityById(id), __blueprints.uel0001
    local missing = {}
    for name, entry in bp.Enhancements do
        if type(entry) == 'table' and entry.BuildableCategoryAdds and not commander:HasEnhancement(name) then
            missing[entry.BuildableCategoryAdds] = true
        end
    end
    local texts = {}
    for _, text in bp.Economy.BuildableCategory do
        if not missing[text] then table.insert(texts, text) end
    end
    local can = {}
    for _, unit in hand.units do
        if commander:CanBuild(unit) then table.insert(can, unit) end
    end

    local named = hand.read(table.concat(texts, ','))
    local allowed = ' ' .. table.concat(can, ' ') .. ' '
    local beyond, without = '', ''
    for _, unit in can do
        if not string.find(' ' .. named .. ' ', ' ' .. unit .. ' ', 1, true) then beyond = beyond .. ' ' .. unit end
    end
    for unit in string.gfind(named, '%S+') do
        if not string.find(allowed, ' ' .. unit .. ' ', 1, true) then without = without .. ' ' .. unit end
    end
    return table.getn(can), beyond, without, commander:CanBuild('ueb0201'),
        hand.has.ueb0201.BUILTBYTIER2COMMANDER or false
end
