-- Makes a profile as the dialog of the game does, and in FAF shows the main view as a match would show it to
-- this player. Returns the options of the picture that are not at their default then, "" if all are.
local prefs = import('/lua/user/prefs.lua')
local logic = import('/lua/options/optionslogic.lua')
local before = GetPreference('profile') or {}
prefs.CreateProfile('A new player')
logic.GetCurrent()
local other = {}
for _, key in {'fidelity', 'shadow_quality', 'shadow_resolution', 'shadow_render_distance', 'level_of_detail',
               'bloom_render', 'render_skydome', 'texture_level', 'antialiasing'} do
    local item = logic.FindOptionItem(key)
    if item and GetOptions(key) ~= item.default then
        table.insert(other, key .. ' ' .. tostring(GetOptions(key)))
    end
end
if logic.FindOptionItem('shadow_render_distance') then
    import('/lua/ui/game/worldview.lua').MapControls.WorldCamera:Register('WorldCamera', nil, '', 2)
end
SetPreference('profile', before)
return table.concat(other, ', ')
