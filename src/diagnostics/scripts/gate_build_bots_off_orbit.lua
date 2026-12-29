-- How far the drones are from the circle on which they should fly round what is being built: the nearest
-- each has ever been, as a part of the circle's radius, and of these the largest. -1 if one is gone.
local function distance(a, b)
    return math.sqrt((a[1] - b[1]) * (a[1] - b[1]) + (a[3] - b[3]) * (a[3] - b[3]))
end
local foot = __b20_target:GetBlueprint().Footprint
local reach = math.max(foot.SizeX, foot.SizeZ) * 0.5 + 2
local worst, alive = 0, 0
for i, bot in __b20_bots do
    if not bot:BeenDestroyed() then
        alive = alive + 1
        local air = bot:GetBlueprint().Air
        local low = math.max(0.1, air.CirclingRadiusChangeMinRatio)
        local high = math.max(low, air.CirclingRadiusChangeMaxRatio)
        local radius = math.max(4, reach * (low + high) * 0.5)
        local off = math.abs(distance(bot:GetPosition(), __b20_target:GetPosition()) - radius) / radius
        __b20_best[i] = math.min(__b20_best[i] or off, off)
        worst = math.max(worst, __b20_best[i])
    end
end
return alive == 3 and worst or -1
