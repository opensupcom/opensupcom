-- Tells the builder in that global to put up something beside itself, and nothing else.
return function(global, blueprint, dx, dz)
    local builder = rawget(_G, global)
    local at = builder:GetPosition()
    IssueClearCommands({builder})
    IssueBuildMobile({builder}, {at[1] + dx, at[2], at[3] + dz}, blueprint, {})
end
