-- Whether the ping of the interface is in Sync, at its place. SimPing.lua adds 2 to the height before it
-- makes the marker.
assert(type(Sync.Ping) == 'table' and Sync.Ping[1],
    'SimPing.SendData must have published the ping (SimPing.lua:136)')
local at = Sync.Ping[1].Location
assert(type(at) == 'table', 'the ping position must have crossed as a table')
assert(at[1] == 10 and at[2] == 22 and at[3] == 30,
    'ping Location must round-trip and take SimPing.lua:33s +2, got ' ..
    tostring(at[1]) .. ',' .. tostring(at[2]) .. ',' .. tostring(at[3]))
