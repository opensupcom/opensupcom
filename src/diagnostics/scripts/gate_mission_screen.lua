-- Whether a film runs, and how many of these can be seen: the economy bar, the menu's tab and the
-- list of objectives.
local function seen(control)
    return control and not IsDestroyed(control) and not control:IsHidden() and 1 or 0
end
local panels = seen(import('/lua/ui/game/economy.lua').GUI.bg) + seen(import('/lua/ui/game/tabs.lua').controls.parent) +
    seen(import('/lua/ui/game/objectives2.lua').controls.bg)
return import('/lua/ui/game/gamemain.lua').IsNISMode(), panels
