-- Tells the builder in that global to put up something at a place.
return function(global, blueprint, x, z)
    IssueBuildMobile({rawget(_G, global)}, {x, 0, z}, blueprint, {})
end
