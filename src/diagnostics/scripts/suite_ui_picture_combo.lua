-- The list of pictures by which the lobby lets a player choose a faction, in __bmpcombo_test.
local pictures = {'/faction_icon-sm/uef_ico.dds',
                  '/faction_icon-sm/aeon_ico.dds',
                  '/faction_icon-sm/cybran_ico.dds',
                  '/faction_icon-sm/random_ico.dds'}
local combo = import('/lua/ui/controls/combo.lua').BitmapCombo(GetFrame(0), pictures, 4, nil, nil,
    'UI_Tab_Rollover_01', 'UI_Tab_Click_01')
combo.Left:Set(300)
combo.Top:Set(300)
combo.Width:Set(60)
combo.Depth:Set(GetFrame(0):GetTopmostDepth() + 10)
rawset(_G, '__bmpcombo_test', combo)
return combo ~= nil
