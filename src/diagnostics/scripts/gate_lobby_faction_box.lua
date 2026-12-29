-- For the log: the box for the faction. Returns where its middle is.
local combo = rawget(_G, '__fc')
local count = 0
for _ in combo._array do count = count + 1 end
LOG('B17 faction combo: items=', count, ' curIndex=', combo._curIndex,
    ' disabled=', combo:IsDisabled(), ' hidden=', combo:IsHidden(),
    ' bounds=', combo:Left(), combo:Top(), combo:Right(), combo:Bottom(), ' depth=', combo:Depth())
rawset(_G, '__fc_before', combo._curIndex)
return combo.Left() + combo.Width() / 2, combo.Top() + combo.Height() / 2
