-- Shows the panel for the unit under the mouse, as each frame does. Returns what its first line says, and
-- what this blueprint is called.
return function(id)
    local panel = import('/lua/ui/game/unitview.lua')
    panel.UpdateWindow(GetRolloverInfo())
    return panel.controls.name:GetText(), LOC(__blueprints[id].Description)
end
