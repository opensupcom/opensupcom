-- Each army whose place in the mission's save file has been worked through, for its base manager is
-- there: who it is, and which of the alliances it has there it does not have in the match.
return function(_)
    local done, wrong = '', ''
    for index, name in ListArmies() do
        if ArmyBrains[index].PBM then
            done = done .. name .. ' '
            for other, kind in Scenario.Armies[name].Alliances or {} do
                local to = GetArmyBrain(other):GetArmyIndex()
                local is = IsAlly(index, to) and 'Ally' or IsEnemy(index, to) and 'Enemy' or 'Neutral'
                if to ~= index and is ~= kind then
                    wrong = wrong .. name .. ' to ' .. other .. ' is ' .. is .. ', not ' .. kind .. '; '
                end
            end
        end
    end
    return done, wrong
end
