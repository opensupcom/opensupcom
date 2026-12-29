-- The interface is hidden after it is built, and the provider has the functions for the loading screen.
local gm = import('/lua/ui/game/gamemain.lua')
assert(rawget(gm, 'gameUIHidden') == true,
       'HUD must be built HIDDEN (retail contract)')
-- The provider that part 4 has kept, because gamemain.lua's own is local to the
-- file.
local prov = rawget(_G, '__gameui_test_provider')
assert(type(prov) == 'table', 'provider instance must exist')
assert(type(rawget(prov, 'StartLoadingDialog')) == 'function',
       'provider.StartLoadingDialog must be installed')
assert(type(rawget(prov, 'StopLoadingDialog')) == 'function',
       'provider.StopLoadingDialog must be installed')
