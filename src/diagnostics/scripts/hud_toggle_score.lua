-- Does tabs.lua's ToggleScore call the score panel's function once? The function itself does nothing
-- when there is no bar.
local score = import('/lua/ui/game/score.lua')
local original = score.ToggleScoreControl
local calls = 0
score.ToggleScoreControl = function()
    calls = calls + 1
    return original()
end
import('/lua/ui/game/tabs.lua').ToggleScore()
score.ToggleScoreControl = original
return calls == 1
