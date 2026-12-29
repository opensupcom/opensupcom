-- Opens the skirmish lobby by the menu's button, without the question about the tutorial.
import('/lua/user/prefs.lua').SetToCurrentProfile('MenuTutorialPrompt', true)
import('/lua/ui/menus/main.lua').ButtonSkirmish()
