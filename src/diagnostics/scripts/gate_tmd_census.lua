-- Finds the units for the test of missile defences: a building against tactical missiles, one of these with a
-- Flare, because the two stop a missile in different ways, and the tactical missile of a launcher building.
-- Returns the three, and a line for the log.
local defence, flare, missile, launcher
local health, weapons, missiles = 0, 0, 0
local function categories_of(bp)
    local has = {}
    if bp.Categories then
        for _, category in bp.Categories do has[category] = true end
    end
    return has
end
for id, bp in __blueprints do
    local has = categories_of(bp)
    if bp.Weapon then
        for _, w in bp.Weapon do
            -- Of a building, the first by name: the commander's missile stands three beams, and at its
            -- speed the tower has the time for two.
            local shot = has.STRUCTURE and w.ProjectileId and __blueprints[string.lower(w.ProjectileId)]
            if shot and (not launcher or id < launcher) then
                local shot_has = categories_of(shot)
                if shot_has.TACTICAL and shot_has.MISSILE then
                    missile, launcher = string.lower(w.ProjectileId), id
                    health = shot.Defense and shot.Defense.Health or 0
                end
            end
            if w.TargetType == 'RULEWTT_Projectile' and (w.Damage or 0) > 0 then
                weapons = weapons + 1
                -- Half of these are against strategic missiles and would rightly refuse.
                if has.STRUCTURE and string.find(w.TargetRestrictOnlyAllow or '', 'TACTICAL') then
                    defence = defence or id
                    if w.Flare and w.Flare.Radius then flare = flare or id end
                end
            end
        end
    elseif has.TACTICAL and has.MISSILE then
        missiles = missiles + 1
    end
end
return defence, flare, missile,
    'antiProjWeapons=' .. weapons .. ' tacticalMissileProjectiles=' .. missiles ..
    ' flown=' .. tostring(missile or false) .. ' of ' .. tostring(launcher or false) .. ' health=' .. health
