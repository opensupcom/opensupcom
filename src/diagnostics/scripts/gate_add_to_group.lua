-- Adds a unit to the group in that global. It has so much health that it lives through the test: this counts
-- hits, not kills. With `hold_fire` it does not shoot back, with `target_x` it goes there along its line.
return function(group, blueprint, army, x, z, health, hold_fire, target_x)
    local unit = CreateUnit(blueprint, army, x, GetSurfaceHeight(x, z), z)
    if not unit then return end
    unit:SetMaxHealth(health)
    unit:SetHealth(unit, health)
    if hold_fire then unit:SetFireState(1) end
    if target_x then IssueMove({unit}, {target_x, GetSurfaceHeight(target_x, z), z}) end
    table.insert(rawget(_G, group), unit)
end
