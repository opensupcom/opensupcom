-- Lets one beat come, and then reads the bar for the mass in store. Returns the error of the beat ('' for
-- none), whether there is a bar, its largest number, its number, and the part of it that is filled (-999
-- for NaN, which comes of dividing by 0), then maxStorage and stored of GetEconomyTotals, and how wide the
-- bar and its filled part are drawn.
local ran, why = pcall(import('/lua/ui/game/gamemain.lua').OnBeat)
why = ran and '' or tostring(why)
local GUI = import('/lua/ui/game/economy.lua').GUI
local bar = GUI and GUI.mass and GUI.mass.storageBar
if not bar then return why, false end
local part = bar:_CalcRangePercent()
if part ~= part then part = -999 end
local totals = GetEconomyTotals()
return why, true, bar._rangeMax or -1, bar._value and bar._value() or -1, part,
    totals.maxStorage.MASS, totals.stored.MASS,
    bar.Right() - bar.Left(), bar._bar.Right() - bar._bar.Left()
