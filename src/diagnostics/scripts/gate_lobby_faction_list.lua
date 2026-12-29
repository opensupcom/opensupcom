-- For the log: the open list of factions. Returns where the middle of its second entry is, which is kept in
-- a global.
local combo = rawget(_G, '__fc')
local target = combo._list[2] or combo._list[1]
LOG('B17 after open: dd hidden=', combo._dropdown:IsHidden(),
    ' row2 bounds=', target:Left(), target:Top(), target:Right(), target:Bottom(), ' row2 depth=', target:Depth())
rawset(_G, '__fc_row', target)
return target:Left() + target:Width() / 2, target:Top() + target:Height() / 2
