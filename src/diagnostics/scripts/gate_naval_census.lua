-- Finds the fastest ship without weapons, and the ships with a gun of middle range, so that two of them fit
-- on the map. Both are kept in globals.
__osc_naval_ids = { fast = nil, fast_speed = 0 }
__osc_naval_guns = {}
for id, bp in __blueprints do
    local has = {}
    for _, category in (bp.Categories or {}) do has[category] = true end
    local speed = bp.Physics and bp.Physics.MaxSpeed or 0
    -- The map's own boats are CIVILIAN and cannot be selected.
    if has.NAVAL and has.MOBILE and has.SELECTABLE and not has.CIVILIAN
       and not has.EXPERIMENTAL and not has.CARRIER and speed > 0 then
        if table.getn(bp.Weapon or {}) == 0 then
            if speed > __osc_naval_ids.fast_speed then
                __osc_naval_ids.fast = id
                __osc_naval_ids.fast_speed = speed
            end
        else
            for _, w in (bp.Weapon or {}) do
                local range = w.MaxRadius or 0
                if range >= 80 and range <= 500 then
                    __osc_naval_guns[id] = range
                    break
                end
            end
        end
    end
end
