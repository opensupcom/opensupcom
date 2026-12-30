-- The colour of an army's square in the score panel, as it was last set, or nil if the army has no line there.
return function(army)
    for _, line in import('/lua/ui/game/score.lua').controls.armyLines do
        if line.armyID == army and line.color then return line.color._color[1] end
    end
end
