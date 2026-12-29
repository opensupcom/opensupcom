-- For the log: the same list after a click on its box. Returns where its first row is.
local list = rawget(_G, '__ai_list')
local dropdown = list:GetParent():GetParent()
LOG('after click: dd hidden=', dropdown:IsHidden(), ' dd depth=', dropdown:Depth(),
    ' list depth=', list:Depth(), ' topmost=', GetFrame(0):GetTopmostDepth())
LOG('after click: dd bounds=', dropdown:Left(), dropdown:Top(), dropdown:Right(), dropdown:Bottom())
LOG('after click: list bounds=', list:Left(), list:Top(), list:Right(), list:Bottom())
LOG('after click: list hidden=', list:IsHidden(), ' ddm hidden=', list:GetParent():IsHidden(),
    ' list alpha=', list:GetAlpha())
return list:Left() + 10, list:Top() + 5
