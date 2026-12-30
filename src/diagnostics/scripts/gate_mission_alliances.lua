-- Each army whose place in the mission's save file has been worked through, for its base manager is
-- there: who it is, and which of the alliances it has there it does not have in the match. An army
-- that the file does not name is no enemy.
return function(_)
    local done, wrong = '', ''
    for index, name in ListArmies() do
        if ArmyBrains[index].PBM then
            done = done .. name .. ' '
            local said = Scenario.Armies[name].Alliances or {}
            for to, other in ListArmies() do
                if to ~= index and not said[other] and IsEnemy(index, to) then
                    wrong = wrong .. name .. ' to ' .. other .. ' is Enemy, and the file says nothing; '
                end
            end
            for other, kind in said do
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
