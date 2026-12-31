-- OPTIONS_SetCustomData for each list that depends on the device (exe 0x00910e80 to 0x00912139); what
-- is in options.lua are examples. Ours is a window whose size the player drags, on one screen. For
-- every profile, since the player can change to another at any time.
local logic = import('/lua/options/optionslogic.lua')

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

-- Fidelity Low was made for the chips of 2004, and we leave it out: Medium is then the lower of two
-- steps. Whoever has chosen Low gets that one.
local fidelity = {}
for _, state in ipairs(logic.FindOptionItem('fidelity').custom.states) do
    if state.key == 1 then
        table.insert(fidelity, {text = '<LOC lobui_0260>Normal', key = 1})
    elseif state.key > 1 then
        table.insert(fidelity, state)
    end
end
-- The game's preset Low still asks for it.
local set_value = logic.SetValue
logic.SetValue = function(key, value, skip_update)
    if key == 'fidelity' and value < 1 then
        value = 1
    end
    return set_value(key, value, skip_update)
end

-- The original names a default too: always 1 for the quality of the picture, whatever the chip (exe
-- 0x00911cf6). We begin with the best, which every chip that we run on can do: the highest key that
-- the option has, if there is no `value` here. `new` is an option that did nothing before we named
-- its default.
local best = {
    fidelity = {new = true, custom = {states = fidelity}},
    shadow_quality = {new = true},
    texture_level = {new = true, value = 0},
    -- FAF's shadows may be finer than its own 2048.
    shadow_resolution = {new = true, value = 4096, custom = {min = 512, max = 4096, inc = 256}},
    shadow_render_distance = {},
    level_of_detail = {},
    bloom_render = {},
}

local function highest(custom)
    local key = custom.max or 0
    for _, state in ipairs(custom.states or {}) do
        key = math.max(key, state.key)
    end
    return key
end

local function offers(states, value)
    for _, state in ipairs(states) do
        if state.key == value then
            return true
        end
    end
    return false
end

local known = GetPreference('options_overrides') or {}
local profiles = GetPreference('profile.profiles') or {}
local changed = false
for key, begin in pairs(best) do
    local item = logic.FindOptionItem(key)
    if item then
        local custom = begin.custom or item.custom
        local value = begin.value or highest(custom)
        -- While the option did nothing we drew the best for everybody. A profile from then goes on
        -- like that, but for somebody who had chosen 0: no shadows, or the lowest Fidelity.
        if begin.new and not (known[key] and known[key].default) then
            for _, profile in pairs(profiles) do
                if profile.options and profile.options[key] and profile.options[key] ~= 0 then
                    profile.options[key] = value
                    changed = true
                end
            end
        end
        logic.SetCustomData(key, custom, value)
    end
end
-- Only the default is ours. The steps would be kept as they are today, also after an update of FAF.
local named = GetPreference('options_overrides') or {}
for key in pairs(best) do
    if named[key] then
        named[key].custom = nil
    end
end
SetPreference('options_overrides', named)
for key, states in pairs(lists) do
    logic.SetCustomData(key, {states = states}, states[1].key)
end
lists.fidelity = fidelity
for key, states in pairs(lists) do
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
