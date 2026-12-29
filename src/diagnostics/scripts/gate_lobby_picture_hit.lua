-- For the log: which entry of the list a click on the second one gets to.
local hit, list = rawget(_G, '__bc_hit'), rawget(_G, '__bmp_combo')._list
local which = 'NOT-an-item'
for i, item in list do
    if hit == item then which = 'item ' .. i end
end
LOG('hit is: ', which)
local second = list[2]
LOG('item2 bounds=', second:Left(), second:Top(), second:Right(), second:Bottom(), ' depth=', second:Depth())
LOG('hit is item2=', hit == second, ' hit depth=', hit:Depth(),
    ' hit bounds=', hit:Left(), hit:Top(), hit:Right(), hit:Bottom())
