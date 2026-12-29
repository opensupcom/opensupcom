-- For the log: the list of an open place in the lobby, and the box that it belongs to, which is kept in a
-- global.
local list = rawget(_G, '__ai_list')
local dropdown = list:GetParent():GetParent()
local text = dropdown:GetParent()
local combo = text:GetParent():GetParent()
rawset(_G, '__ai_combo', combo)
LOG('combo name=', combo:GetName(), ' hidden=', combo:IsHidden(), ' disabled=', combo:IsDisabled())
LOG('title text=[', text:GetText(), ']')
LOG('combo bounds=', combo:Left(), combo:Top(), combo:Right(), combo:Bottom())
LOG('dd hidden=', dropdown:IsHidden(), ' dd depth=', dropdown:Depth())
LOG('list bounds=', list:Left(), list:Top(), list:Right(), list:Bottom())
LOG('list depth=', list:Depth(), ' topmost=', GetFrame(0):GetTopmostDepth())
LOG('list scroll sel=', list:GetSelection())
