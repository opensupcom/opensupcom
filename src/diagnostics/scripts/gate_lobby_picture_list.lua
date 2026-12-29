-- For the log: the open list of pictures. Returns where the middle of its second entry is.
local combo = rawget(_G, '__bmp_combo')
local dropdown = combo._dropdown
LOG('BitmapCombo after open: dd hidden=', dropdown:IsHidden(),
    ' dd bounds=', dropdown:Left(), dropdown:Top(), dropdown:Right(), dropdown:Bottom(),
    ' dd depth=', dropdown:Depth())
rawset(_G, '__bc_before', combo._curIndex)
local item = combo._list[2] or combo._list[1]
return item:Left() + item:Width() / 2, item:Top() + item:Height() / 2
