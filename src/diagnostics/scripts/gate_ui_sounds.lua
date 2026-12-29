-- Sound() and PlaySound/StopSound in the menu.
local s = Sound({Cue = 'UI_Menu_Click_01', Bank = 'Interface'})
assert(type(s) == 'table' and s.Cue == 'UI_Menu_Click_01',
       'Sound() must pass the descriptor through')
local h = PlaySound(s)
assert(type(h) == 'number', 'PlaySound must return a handle')
-- A sound by its name, music, and StopSound
local m = PlaySound(Sound({Cue = 'Main_Menu', Bank = 'Music'}))
assert(type(m) == 'number', 'PlaySound must return a handle for music')
StopSound(m)
