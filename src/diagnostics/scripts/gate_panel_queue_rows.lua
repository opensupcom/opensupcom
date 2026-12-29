-- What the panel shows of a factory's queue: how many rows its grid has (-1 without a grid), how many of
-- them are stacks of units, and how many units these hold.
local controls = import('/lua/ui/game/construction.lua').controls
local grid = controls and controls.secondaryChoices
if not grid or not grid.DisplayData then return -1, 0, 0 end
local rows, stacks, total = table.getn(grid.DisplayData), 0, 0
for i = 1, rows do
    local entry = grid.DisplayData[i]
    if entry and entry.type == 'queuestack' then
        stacks = stacks + 1
        total = total + (tonumber(entry.count) or 0)
    end
end
return rows, stacks, total
