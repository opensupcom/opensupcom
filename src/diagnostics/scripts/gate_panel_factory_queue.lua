-- What SetCurrentFactoryForQueueDisplay gives for the selected factory: how many units are selected, how
-- many rows there are, how many units they hold and which. By number, because `for x in t` is another loop.
local selected = GetSelectedUnits() or {}
local rows, total, ids = 0, 0, ''
if selected[1] then
    local queue = SetCurrentFactoryForQueueDisplay(selected[1])
    if type(queue) == 'table' then
        rows = table.getn(queue)
        for i = 1, rows do
            if queue[i] then
                total = total + (tonumber(queue[i].count) or 0)
                ids = ids .. ' ' .. tostring(queue[i].id) .. 'x' .. tostring(queue[i].count)
            end
        end
    end
end
return table.getn(selected), rows, total, ids
