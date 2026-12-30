-- The trucks of the first mission: how many the mission has made, how many it has counted as lost and as
-- arrived, and how many of the rest have a first order that ends within a few steps of this place.
return function(x, z)
    local going = 0
    for _, truck in ScenarioInfo.Trucks do
        local order = not truck:BeenDestroyed() and truck:GetCommandQueue()[1]
        if order and VDist2(order.x, order.z, x, z) < 3 then going = going + 1 end
    end
    return ScenarioInfo.TrucksCreated, ScenarioInfo.TrucksDestroyed, ScenarioInfo.TrucksEscorted, going
end
