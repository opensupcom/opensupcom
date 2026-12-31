-- The options of the picture for which a preset, or the default, names a step that their list does not
-- have. An open options screen would go on showing the old one. And Fidelity, if its list has the step
-- that we leave out. "" if there are none.
local logic = import('/lua/options/optionslogic.lua')
local missing = {}
local function ask(item, value)
    for _, state in item.custom.states do
        if state.key == value then
            return
        end
    end
    table.insert(missing, item.key .. ' ' .. tostring(value))
end

local keys = {'fidelity', 'shadow_quality', 'texture_level', 'level_of_detail', 'bloom_render', 'render_skydome'}
for _, key in keys do
    local item = logic.FindOptionItem(key)
    ask(item, item.default)
    item.control = {}
    item.change = function(_, value) ask(item, value) end
end
for _, state in logic.FindOptionItem('fidelity').custom.states do
    if state.key < 1 then
        table.insert(missing, 'fidelity offers Low')
    end
end
local presets = logic.FindOptionItem('fidelity_presets')
for _, state in presets.custom.states do
    presets.update(nil, state.key)
end
for _, key in keys do
    local item = logic.FindOptionItem(key)
    item.control, item.change = nil, nil
end
return table.concat(missing, ', ')
