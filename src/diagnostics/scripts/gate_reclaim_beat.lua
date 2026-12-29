-- Lets one beat come, and reads what the economy says of the reclaimed: all of it, mass and energy, what
-- comes in of both, and the numbers beside the bar for mass: reclaimed now, reclaimed in all, and coming in.
-- -1 for a number that this game does not show.
import('/lua/ui/game/gamemain.lua').OnBeat()
local totals = GetEconomyTotals()
local bar = import('/lua/ui/game/economy.lua').GUI.mass
local function shown(control)
    return control and tonumber((string.gsub(control:GetText(), '+', ''))) or -1
end
return totals.reclaimed.MASS, totals.reclaimed.ENERGY, totals.income.MASS, totals.income.ENERGY,
    shown(bar.reclaimDelta), shown(bar.reclaimTotal), shown(bar.income)
