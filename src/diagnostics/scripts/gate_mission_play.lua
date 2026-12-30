-- Plays a mission by its objectives, for there is nobody who fights. 'watch' begins, before the
-- mission gives the first. Then, called once a second, it shoots at what is to be destroyed, and an
-- objective of another kind is fulfilled by hand after `patience` seconds, one at a time, because
-- the script begins a film at some. Timers run out, and what has to live cannot die: that is over
-- when the rest is. Returns what has happened since the last time, a line each.
return function(what, patience)
    local play = rawget(_G, 'osc_play')
    local function note(objective, text)
        play.said = play.said .. string.format('%d s: %s "%s" (%s): %s\n', GetGameTimeSeconds(), objective.type,
            LOC(objective.title), objective.kind, text)
    end
    if what == 'watch' then
        play = { said = '', objectives = {} }
        rawset(_G, 'osc_play', play)
        local Objectives = import('/lua/SimObjectives.lua')
        for _, name in { 'Kill', 'Capture', 'KillOrCapture', 'Reclaim', 'Locate', 'SpecificUnitsInArea',
            'CategoriesInArea', 'ArmyStatCompare', 'UnitStatCompare', 'CategoryStatCompare', 'Protect', 'Timer',
            'Unknown', 'Basic' } do
            local kind, make = name, Objectives[name]
            Objectives[kind] = function(a, b, c, d, e, f, g)
                local it = make(a, b, c, d, e, f, g)
                if not it.AddResultCallback then return it end -- a bonus objective is none
                local objective = { it = it, type = a, title = c, kind = kind, at = GetGameTimeSeconds(),
                    target = type(e) == 'table' and e or f or {}, action = e }
                table.insert(play.objectives, objective)
                note(objective, 'given')
                it:AddResultCallback(function(result)
                    note(objective, (result and 'fulfilled' or 'FAILED') .. (objective.how or ', by itself'))
                end)
                return it
            end
        end
        return
    end

    local shooter
    for _, unit in ArmyBrains[1]:GetListOfUnits(categories.ALLUNITS, false) do shooter = shooter or unit end
    -- By SetCanTakeDamage: at SetCanBeKilled(false) PauseUnitDeath of ScenarioFramework.lua, which the
    -- missions use for their commanders, says that the unit has been killed.
    local function undying(unit)
        if unit and not unit:BeenDestroyed() and not unit:IsDead() then
            unit:SetCanTakeDamage(false)
        end
    end
    local function shoot(units)
        for _, unit in units or {} do
            if shooter and not unit:BeenDestroyed() and not unit:IsDead() then
                Damage(shooter, unit:GetPosition(), unit, unit:GetMaxHealth() * 100, 'Normal')
            end
        end
    end
    if not ScenarioInfo.OpEnded then undying(ScenarioInfo.PlayerCDR) end
    local to_do, by_hand = false, false
    for _, objective in play.objectives do
        to_do = to_do or objective.it.Active and objective.kind != 'Protect'
    end
    if to_do then play.busy = GetGameTimeSeconds() end
    local idle = GetGameTimeSeconds() - (play.busy or 0) > patience
    for _, objective in play.objectives do
        local it, target = objective.it, objective.target
        local waited = GetGameTimeSeconds() - objective.at
        if objective.kind == 'Protect' and not it.Active and not objective.mortal then
            objective.mortal = true -- the script may want them dead now
            for _, unit in target.Units or {} do
                if not unit:BeenDestroyed() then unit:SetCanTakeDamage(true) end
            end
        end
        if it.Active and objective.kind == 'Protect' then
            for _, unit in target.Units or {} do undying(unit) end
        end
        if it.Active and waited > patience and objective.kind != 'Timer' and
            (objective.kind != 'Protect' or idle and not target.Timer) then
            if objective.kind == 'Kill' or objective.kind == 'KillOrCapture' then
                objective.how = ', by shooting'
                shoot(target.Units)
            elseif objective.kind == 'CategoriesInArea' and
                (objective.action == 'kill' or objective.action == 'killorcapture') then
                objective.how = ', by shooting'
                for _, asked in target.Requirements do
                    local there = {}
                    for _, unit in GetUnitsInRect(asked.Rect) or {} do
                        if EntityCategoryContains(asked.Category, unit) and
                            (not asked.ArmyIndex or asked.ArmyIndex == unit:GetArmy()) then
                            table.insert(there, unit)
                        end
                    end
                    shoot(there)
                end
            elseif it.ManualResult and not by_hand then
                by_hand = true
                objective.how = ', by hand'
                it:ManualResult(true)
            end
            if waited > patience + 60 and it.Active and not objective.stuck then
                objective.stuck = true
                note(objective, 'STUCK: shot at for a minute, and not fulfilled')
            end
        end
    end
    local said = play.said
    play.said = ''
    return said
end
