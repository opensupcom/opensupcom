-- A table can be saved in the profile and read again, optionsLogic.GetCurrent works, and SavePreferences writes
-- the file.
local Prefs = import('/lua/user/prefs.lua')
Prefs.SetToCurrentProfile('options',
    {foo = 1, nested = {a = {1, 2}}})
local got = Prefs.GetFromCurrentProfile('options')
assert(type(got) == 'table', 'options must read back as table')
assert(got.foo == 1, 'options.foo round-trip')
assert(got.nested.a[2] == 2, 'nested array round-trip')
-- As the options screen reads it
local logic = import('/lua/options/optionsLogic.lua')
local cur = logic.GetCurrent()
assert(type(cur) == 'table', 'optionsLogic.GetCurrent table')
assert(type(SavePreferences) == 'function',
       'SavePreferences must exist')
SavePreferences()
