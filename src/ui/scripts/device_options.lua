-- OPTIONS_SetCustomData for each list that depends on the device (exe 0x00910e80 to 0x00912139); what
-- is in options.lua are examples. Ours is a window whose size the player drags, on one screen. For
-- every profile, since the player can change to another at any time.
local logic = import('/lua/options/optionslogic.lua')

-- The original names a default too: always 1 for the quality of the picture, whatever the chip (exe
-- 0x00911cf6). We begin with the best, which every chip that we run on can do, and FAF's shadows
-- may be finer than its own 2048.
local best = {
    fidelity = {default = 2},
    shadow_quality = {default = 3, worked = 0},
    texture_level = {default = 0},
    shadow_resolution = {default = 4096, custom = {min = 512, max = 4096, inc = 256}},
}

local samples = {{text = '<LOC OPTIONS_0029>Off', key = 0}}
for _, key in ipairs(GetAntiAliasingOptions()) do
    if key > 0 then
        table.insert(samples, {text = tostring(key / 32), key = key})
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

local known = GetPreference('options_overrides') or {}
logic.GetCurrent()
local profiles = GetPreference('profile.profiles') or {}
local changed = false
for key, begin in pairs(best) do
    local item = logic.FindOptionItem(key)
    if item then
        -- Before we named one, the option did nothing and we drew the best for everybody. A profile
        -- from then goes on like that, but for a choice that did work: no shadows.
        if not (known[key] and known[key].default) then
            for _, profile in pairs(profiles) do
                if profile.options and profile.options[key] and profile.options[key] ~= begin.worked then
                    profile.options[key] = begin.default
                    changed = true
                end
            end
        end
        logic.SetCustomData(key, begin.custom or item.custom, begin.default)
    end
end
-- Only the default is ours. The steps would be kept as they are today, also after an update of FAF.
local named = GetPreference('options_overrides') or {}
for key, begin in pairs(best) do
    if named[key] and not begin.custom then
        named[key].custom = nil
    end
end
SetPreference('options_overrides', named)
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
