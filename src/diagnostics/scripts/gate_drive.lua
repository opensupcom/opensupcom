-- Sends the unit in that global to a place.
return function(global, x, z)
    IssueMove({rawget(_G, global)}, {x, GetSurfaceHeight(x, z), z})
end
