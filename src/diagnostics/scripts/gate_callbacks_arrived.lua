-- Whether the two calls of SimCallback from the interface have come, in order and with all that was in them.
assert(table.getn(OscCbLog) == 2, 'both callbacks must run, got ' .. table.getn(OscCbLog))
local first, second = OscCbLog[1], OscCbLog[2]
assert(first.name == 'OscProbeFirst' and second.name == 'OscProbeSecond',
    'callbacks must run in issue order, got ' .. tostring(first.name) .. ', ' .. tostring(second.name))
local data = first.data
assert(type(data) == 'table', 'Args must arrive as a table')
assert(type(data.a) == 'table' and type(data.a.b) == 'table', 'nested tables must survive the queue')
assert(data.a.b[1] == 1 and data.a.b[2] == 2 and data.a.b[3] == 3,
    'a nested array must survive with its indices')
assert(data.pos.x == 1 and data.pos.y == 2 and data.pos.z == 3, 'a nested record must survive with its keys')
assert(data.flag == true and data.name == 'ping', 'scalars alongside tables must still arrive')
local array = second.data
assert(type(array) == 'table' and array[1] == 7 and array[2] == 8 and array[3] == 9,
    'an array-valued Args must arrive as an array')
