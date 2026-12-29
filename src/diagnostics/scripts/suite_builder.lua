-- A unit of the player's army that is to build `site`, in __osc_bp_unit. Returns its number, its
-- BuildRate, how many entries its BuildableCategory has, and the site's BuildTime.
return function(blueprint, site, x, z)
    local economy = __blueprints[blueprint].Economy or {}
    local unit = CreateUnit(blueprint, GetFocusArmy(), x, GetSurfaceHeight(x, z), z)
    __osc_bp_unit = unit
    return unit and tonumber(unit:GetEntityId()) or 0,
        economy.BuildRate or -1,
        economy.BuildableCategory and table.getn(economy.BuildableCategory) or 0,
        __blueprints[site].Economy.BuildTime or -1
end
