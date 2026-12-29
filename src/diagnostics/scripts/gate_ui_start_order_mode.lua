-- Begins a command mode, for Esc to end it.
-- The scripts block the input while a match loads and let go of it when the
-- commander is there. There is none here.
import('/lua/ui/game/worldview.lua').UnlockInput()
-- No handler of the menu, so that it gets to eschandler.lua
import('/lua/ui/uimain.lua').SetEscapeHandler(nil)
local cm = import('/lua/ui/game/commandmode.lua')
cm.StartCommandMode('order', {name = 'RULEUCC_Move'})
assert(cm.GetCommandMode()[1] == 'order', 'command mode must start')
