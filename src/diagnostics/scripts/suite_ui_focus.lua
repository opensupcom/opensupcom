-- _kf_a says what becomes of its focus in _kf_a_lost and _kf_a_changed, and F11 is a hotkey that
-- sets _kf_hotkey. The map of keys is as the game's own: a table with a console command in `action`.
local control = rawget(_G, '_kf_a')
control.OnLoseKeyboardFocus = function(self)
    rawset(_G, '_kf_a_lost', true)
end
control.OnKeyboardFocusChange = function(self)
    rawset(_G, '_kf_a_changed', true)
end

rawset(_G, '_kf_hotkey', false)
local keys = {F11 = {action = 'UI_Lua rawset(_G, "_kf_hotkey", true)', category = 'ui', order = 1}}
rawset(_G, '_kf_kmt', keys)
IN_AddKeyMapTable(keys)
