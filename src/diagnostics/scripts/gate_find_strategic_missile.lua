-- The blueprint of a missile that the defences against strategic ones shoot at.
for id, bp in __blueprints do
    if not bp.Weapon and bp.Categories then
        local has = {}
        for _, category in bp.Categories do has[category] = true end
        if has.STRATEGIC and has.MISSILE then return id end
    end
end
