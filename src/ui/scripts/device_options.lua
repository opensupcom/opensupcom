-- OPTIONS_SetCustomData for each list that depends on the device (exe 0x00910e80 to 0x00912139); what
-- is in options.lua are examples. Ours is a window whose size the player drags, on one screen. For
-- every profile, since the player can change to another at any time.
local logic = import('/lua/options/optionslogic.lua')

local samples = {{text = '<LOC OPTIONS_0029>Off', key = 0}}
for _, count in pairs(GetAntiAliasingOptions()) do
    if count > 0 then
        table.insert(samples, {text = tostring(count), key = count})
    end
end
local lists = {
    primary_adapter = {{text = '<LOC OPTIONS_0070>Windowed', key = 'windowed'}},
    secondary_adapter = {{text = '<LOC _Disabled>', key = 'disabled'}},
    antialiasing = samples,
}

local function offers(states, value)
    for _, state in ipairs(states) do
        if state.key == value then
            return true
        end
    end
    return false
end

logic.GetCurrent()
local profiles = GetPreference('profile.profiles') or {}
local changed = false
for key, states in pairs(lists) do
    logic.SetCustomData(key, {states = states}, states[1].key)
    for _, profile in pairs(profiles) do
        local value = profile.options and profile.options[key]
        if value ~= nil and not offers(states, value) then
            profile.options[key] = states[1].key
            changed = true
        end
    end
end
if changed then
    SetPreference('profile.profiles', profiles)
end
SavePreferences()
