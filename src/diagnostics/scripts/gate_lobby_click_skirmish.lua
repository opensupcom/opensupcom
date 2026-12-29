-- Clicks "Skirmish" in the main menu, and counts FAF's warnings that UpdateGame() was called before there
-- was an interface.
rawset(_G, '__osc_lobby_flow_before_count', GetNumRootFrames())
import('/lua/user/prefs.lua').SetToCurrentProfile('MenuTutorialPrompt', true)
rawset(_G, '__osc_pre_ui_updategame_warns', 0)
local shipped = WARN
rawset(_G, 'WARN', function(...)
    if string.find(table.concat(arg, ' '), 'pointlessly called before UI creation', 1, true) then
        rawset(_G, '__osc_pre_ui_updategame_warns', rawget(_G, '__osc_pre_ui_updategame_warns') + 1)
    end
    shipped(unpack(arg))
end)
local menu = import('/lua/ui/menus/main.lua')
rawset(_G, '__osc_lobby_flow_button_skirmish_type', type(menu.ButtonSkirmish))
menu.ButtonSkirmish()
