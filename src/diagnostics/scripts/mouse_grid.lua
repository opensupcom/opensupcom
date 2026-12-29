-- A grid of forty rows, which scrolls in Lua as most of the game's controls do, with a scrollbar.
local UIUtil = import('/lua/ui/uiutil.lua')
local Group = import('/lua/maui/group.lua').Group
local grid = import('/lua/maui/grid.lua').Grid(GetFrame(0), 50, 20)
local test = {grid = grid}
rawset(_G, '__m9', test)
grid.Left:Set(300)
grid.Top:Set(100)
grid.Width:Set(100)
grid.Height:Set(200)
grid.Depth:Set(GetFrame(0):GetTopmostDepth() + 10)
grid:AppendCols(1, true)
grid:AppendRows(40, true)
for row = 1, 40 do
    local item = Group(grid)
    item.Width:Set(50)
    item.Height:Set(20)
    grid:SetItem(item, 1, row, true)
end
grid:EndBatch()
test.bar = UIUtil.CreateVertScrollbarFor(grid)
