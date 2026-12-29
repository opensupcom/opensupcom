-- The game's own question whether to leave.
local UIUtil = import('/lua/ui/uiutil.lua')
rawset(_G, '__osc_capture_quit_dialog', UIUtil.QuickDialog(GetFrame(0), "Are you sure you'd like to exit?",
    'Yes', nil, 'Save', nil, 'No', nil, false, {worldCover = true}))
