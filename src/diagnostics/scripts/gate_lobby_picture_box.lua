-- For the log: a box with a list of pictures. Returns where its middle is.
local combo = rawget(_G, '__bmp_combo')
local count = 0
for _ in combo._list do count = count + 1 end
LOG('BitmapCombo: items=', count, ' dd hidden=', combo._dropdown:IsHidden(),
    ' bounds=', combo:Left(), combo:Top(), combo:Right(), combo:Bottom())
local item = combo._list[1]
LOG('BitmapCombo item1 bounds=', item:Left(), item:Top(), item:Right(), item:Bottom())
return combo.Left() + combo.Width() / 2, combo.Top() + combo.Height() / 2
