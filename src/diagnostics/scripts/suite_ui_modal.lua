-- Makes _ic_dlg modal as the game's dialogs are. _ic_enter and _ic_esc say which key it has heard.
local dialog = rawget(_G, '_ic_dlg')
dialog.OnDestroy = function(self) end
rawset(_G, '_ic_esc', false)
rawset(_G, '_ic_enter', false)
import('/lua/ui/uiutil.lua').MakeInputModal(dialog,
    function() rawset(_G, '_ic_enter', true) end,
    function() rawset(_G, '_ic_esc', true) end)
