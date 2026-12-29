-- The tooltip can be shown for every unit there is: FAF's looks for abilities, and which of its functions
-- run depends on the unit. The number of aircraft is checked, too.
local UVD = import('/lua/ui/game/unitviewDetail.lua')
if not rawget(UVD, 'View') then
    UVD.SetupUnitViewLayout(GetFrame(0))
end

-- For the log: which ability it was. This is the loop of unitviewDetail.lua.
-- Vanilla has none.
local function attribute(bp, showErr)
    local exists = rawget(UVD, 'IsAbilityExist')
    local descs = rawget(UVD, 'GetAbilityDesc')
    if type(exists) ~= 'table' then
        return 'no IsAbilityExist table (vanilla)'
    end
    for aid, func in exists do
        local ok1, res = pcall(func, bp)
        if not ok1 then
            return aid..' [predicate]'
        end
        if res and descs and descs[aid] then
            local ok2 = pcall(descs[aid], bp)
            if not ok2 then
                return aid..' [description]'
            end
        end
    end
    -- None of the abilities, so it is something else.
    return 'outside the ability loop: '..tostring(showErr)
end

-- Units only, by EntityCategoryGetUnitList; __blueprints has projectiles and props
-- as well.
local ids = EntityCategoryGetUnitList(categories.ALLUNITS)
local entries, units, flying, failed = table.getn(ids), 0, 0, 0
local failedAir = 0
local bad, noturn = {}, {}   -- bad: cause -> {n, eg, air}
for _, id in ids do
    local bp = __blueprints[id]
    if type(bp) == 'table' then
        units = units + 1
        local canfly = bp.Air and bp.Air.CanFly
        if canfly then
            flying = flying + 1
            -- By its name, so that the log says which field is missing.
            if type(bp.Air.TurnSpeed) ~= 'number' and
               table.getn(noturn) < 8 then
                table.insert(noturn, id)
            end
        end
        local shown, showErr = pcall(UVD.Show, bp, nil, id)
        if not shown then
            failed = failed + 1
            if canfly then failedAir = failedAir + 1 end
            -- By their cause, since many units may lack the same field.
            local why = attribute(bp, showErr)
            if bad[why] then
                bad[why].n = bad[why].n + 1
                if canfly then bad[why].air = bad[why].air + 1 end
            else
                bad[why] = { n = 1, eg = id,
                             air = canfly and 1 or 0 }
            end
        end
    end
end

LOG('rollover sweep: ', entries, ' unit ids, ', units,
    ' resolved blueprints, ', flying, ' can fly, ', failed,
    ' raised')
assert(units > 0, 'no unit blueprints in __blueprints — vacuous')
assert(flying > 0,
       'no blueprint with Air.CanFly — the aircraft population is '
       ..'empty, so this gate proves nothing')
assert(table.getn(noturn) == 0,
       'aircraft with a non-numeric Air.TurnSpeed: '
       ..table.concat(noturn, ' '))
local causes = {}
for why, v in bad do
    table.insert(causes, why..' x'..v.n..' ('..v.air
                 ..' airborne, e.g. '..v.eg..')')
end
-- Aircraft by themselves.
assert(failedAir == 0,
       failedAir..' of '..flying..' AIRCRAFT raised in '
       ..'UnitViewDetail.Show: '..table.concat(causes, ' | '))
assert(failed == 0,
       failed..' blueprints raised in UnitViewDetail.Show, '
       ..table.getn(causes)..' distinct causes: '
       ..table.concat(causes, ' | '))
