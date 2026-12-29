-- For the log: which control a click on the middle of the box gets to, and what that one stands in.
local hit, combo = rawget(_G, '__ai_hit2'), rawget(_G, '__ai_combo')
LOG('combo center hit name=[', hit:GetName(), '] depth=', hit:Depth(), ' is combo=', hit == combo)
LOG('combo depth=', combo:Depth())
local parent = hit:GetParent()
while parent do
    LOG('  ancestor name=[', parent:GetName(), '] depth=', parent:Depth())
    parent = parent:GetParent()
end
