-- Counts the weapons of all blueprints: all, those that aim ahead of a moving target, and of these the ones
-- whose missile follows it, the ones whose shell falls, the others, and the ones without a projectile.
local total, lead, track, ballistic, straight, none = 0, 0, 0, 0, 0, 0
for _, bp in __blueprints do
    if bp.Weapon then
        for _, w in bp.Weapon do
            total = total + 1
            if w.LeadTarget ~= false then
                lead = lead + 1
                local shot = w.ProjectileId and __blueprints[string.lower(w.ProjectileId)]
                if not shot then
                    none = none + 1
                elseif shot.Physics and shot.Physics.TrackTarget then
                    track = track + 1
                elseif shot.Physics and shot.Physics.UseGravity then
                    ballistic = ballistic + 1
                else
                    straight = straight + 1
                end
            end
        end
    end
end
return total, lead, track, ballistic, straight, none
