-- How many blueprints have a radius of sight, radar, sonar and omni.
local counts = {}
for i, field in {'VisionRadius', 'RadarRadius', 'SonarRadius', 'OmniRadius'} do
    counts[i] = 0
    for _, bp in __blueprints do
        if bp.Intel and (bp.Intel[field] or 0) > 0 then counts[i] = counts[i] + 1 end
    end
end
return unpack(counts)
