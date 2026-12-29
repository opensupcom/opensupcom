-- What gate_watch_sinking has noted, and how high the Sinker is now.
local height = 'nil'
if rawget(_G, '__osc_sinker') then
    local ran, value = pcall(function() return __osc_sinker:GetPosition()[2] end)
    height = ran and tostring(value) or 'gone'
end
local text = {}
for i, entry in {
    {'impact', 'impact'}, {'collider', 'collider'}, {'deathWep', 'deathWep'}, {'shallSink', 'shallSink'},
    {'startSinking', 'startSinking'}, {'destroyUnit', 'destroyUnit'}, {'sinkerMade', 'sinkerMade'},
    {'sinkerY0', 'sinkerY0'}, {'sinkerBp', 'sinkerBp'}, {'sinkSpeed', 'sinkerSink'}, {'sinkLife', 'sinkerLife'},
} do
    text[i] = entry[1] .. '=' .. tostring(__osc_stage[entry[2]])
end
return table.concat(text, ' ') .. ' sinkerNow=' .. height
