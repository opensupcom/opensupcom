-- A list with room for twenty rows and forty in it, with a scrollbar.
local UIUtil = import('/lua/ui/uiutil.lua')
local list = import('/lua/maui/itemlist.lua').ItemList(GetFrame(0))
local test = {list = list, keyed = -2, over = -2}
rawset(_G, '__m9', test)
list:SetFont(UIUtil.bodyFont, 14)
list:SetColors('ffffffff', 'ff000000', 'ff000000', 'ff00ff00', 'ffffffff', 'ff0000ff')
list.Left:Set(300)
list.Top:Set(100)
list.Width:Set(200)
list.Height:Set(20 * list:GetRowHeight())
list.Depth:Set(GetFrame(0):GetTopmostDepth() + 10)
test.empty = list:NeedsScrollBar()
for i = 0, 39 do
    list:AddItem('item ' .. i)
end
list:ShowMouseoverItem(true)
list.OnKeySelect = function(self, row)
    test.keyed = row
end
list.OnMouseoverItem = function(self, row)
    test.over = row
end
test.bar = UIUtil.CreateVertScrollbarFor(list)
