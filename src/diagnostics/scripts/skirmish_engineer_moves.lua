-- Whether engineers came to a base from its own factory or from another base. Wraps three
-- functions of each EngineerManager, which does not change what they do.
local tools = __osc_skirmish

local function watch(manager, moves)
    local add, remove, reassign = manager.AddUnit, manager.RemoveUnit, manager.ReassignUnit

    manager.AddUnit = function(self, unit, dontAssign)
        pcall(function()
            local id, base = unit:GetEntityId(), tostring(self.LocationType)
            local arrivals = moves.arrivals[base]
            if not arrivals then
                arrivals = {built = 0, moved = 0}
                moves.arrivals[base] = arrivals
            end
            local before = moves.units[id]
            if before and before.base ~= base then
                moves.moved = moves.moved + 1
                arrivals.moved = arrivals.moved + 1
                moves.units[id] = {base = base, times = before.times + 1}
            else
                moves.added = moves.added + 1
                arrivals.built = arrivals.built + 1
                moves.units[id] = {base = base, times = before and before.times or 0}
            end
        end)
        return add(self, unit, dontAssign)
    end
    manager.RemoveUnit = function(self, unit)
        moves.removed = moves.removed + 1
        return remove(self, unit)
    end
    manager.ReassignUnit = function(self, unit)
        moves.reassigned = moves.reassigned + 1
        return reassign(self, unit)
    end
end

return function(army)
    local brain = ArmyBrains[army]
    local moves = tools.memory('engineer moves of ' .. army)
    if not moves.units then
        moves.units, moves.arrivals = {}, {}
        moves.added, moves.moved, moves.reassigned, moves.removed = 0, 0, 0, 0
    end
    for _, base in ipairs(tools.bases(brain)) do
        local manager = base.managers.EngineerManager
        if manager and not rawget(manager, '__oscWrapped') then
            rawset(manager, '__oscWrapped', true)
            watch(manager, moves)
        end
    end

    -- Are the ones in the pool those that were moved?
    local moved, stayed = 0, 0
    local pool = brain:GetPlatoonUniquelyNamed('ArmyPool')
    for _, unit in pairs(pool and pool:GetPlatoonUnits() or {}) do
        if unit and not unit.Dead and EntityCategoryContains(categories.ENGINEER, unit) then
            local ok, id = pcall(unit.GetEntityId, unit)
            local known = ok and moves.units[id]
            if known and known.times > 0 then
                moved = moved + 1
            else
                stayed = stayed + 1
            end
        end
    end

    local bases = {}
    for base, arrivals in pairs(moves.arrivals) do
        table.insert(bases, {arrivals.built + arrivals.moved,
            string.format('%s(built=%d,moved-in=%d)', base, arrivals.built, arrivals.moved)})
    end
    table.sort(bases, function(a, b) return a[1] > b[1] end)
    local words = {}
    for i = 1, math.min(5, table.getn(bases)) do
        table.insert(words, bases[i][2])
    end
    return string.format('adds=%d movedIn=%d reassignCalls=%d removes=%d | arrivals: %s'
        .. ' | POOLED engineers: everMoved=%d neverMoved=%d',
        moves.added, moves.moved, moves.reassigned, moves.removed, table.concat(words, ' '), moved, stayed)
end
