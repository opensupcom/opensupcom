-- brain:DecideWhatToBuild(builder, type, template), which the AI asks before every building:
-- the first name, in the entries of that type, that the builder can build now, and nil when
-- there is none (exe 0x0058fed0).
gate.want = 8
gate.ticks = 100

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    local x, z = brain:GetArmyStartPos()
    local function place(bp, dx)
        return CreateUnitHPR(bp, 'ARMY_1', x + dx, GetSurfaceHeight(x + dx, z), z, 0, 0, 0)
    end
    local commander, engineer = place('uel0001', 12), place('uel0105', 18)
    local template = import('/lua/BuildingTemplates.lua').BuildingTemplates[1]
    WaitTicks(5)

    for name, builder in { commander = commander, engineer = engineer } do
        local given, none, wrong = 0, 0, 0
        for _, entry in template do
            local expected
            for _, other in template do
                for k = 2, table.getn(other) do
                    if not expected and other[1] == entry[1] and builder:CanBuild(other[k]) then
                        expected = other[k]
                    end
                end
            end
            local answer = brain:DecideWhatToBuild(builder, entry[1], template)
            if answer ~= expected then wrong = wrong + 1 end
            if answer then given = given + 1 else none = none + 1 end
        end
        gate.row(wrong == 0 and given > 0 and none > 0, 'the ' .. name .. ' and the whole template: '
            .. given .. ' given, ' .. none .. ' not, ' .. wrong .. ' wrong')
    end

    -- By what the blueprints say, without CanBuild.
    local radar, power = 'ueb3101', 'ueb1101'
    gate.row(EntityCategoryContains(categories.BUILTBYTIER1ENGINEER, radar)
        and not EntityCategoryContains(categories.BUILTBYCOMMANDER, radar)
        and brain:DecideWhatToBuild(engineer, 'T1Radar', template) == radar
        and brain:DecideWhatToBuild(commander, 'T1Radar', template) == nil,
        'a radar is for the engineer and not for the commander')
    gate.row(brain:DecideWhatToBuild(commander, 'Thing', { { 'Thing', radar, power } }) == power
        and brain:DecideWhatToBuild(commander, 'thing', { { 'Thing', radar }, { 'Thing', power } }) == power,
        'the next name is tried, in the entry and in the next entry of the type')

    AddBuildRestriction(1, categories.ueb1101)
    gate.row(not engineer:CanBuild(power) and not brain:DecideWhatToBuild(engineer, 'T1EnergyProduction', template),
        'nothing that is taken from the army')
    RemoveBuildRestriction(1, categories.ueb1101)
    gate.row(engineer:CanBuild(power)
        and brain:DecideWhatToBuild(engineer, 'T1EnergyProduction', template) == power, 'and again when it is given back')

    -- FAF's computer sends an engineer that it has captured to build from the list of its own
    -- side. There is nothing in it for that engineer, and the script hands the nothing on.
    local captured = place('url0105', 24)
    WaitTicks(5)
    local nothing = brain:DecideWhatToBuild(captured, 'T1Resource', template)
    gate.row(nothing == nil and engineer:CanBuild('ueb1103') and captured:CanBuild('urb1103') and not captured:CanBuild('ueb1103'),
        'an engineer of another side can build its own extractor and nothing of this list')
    gate.row(not pcall(ParseEntityCategory, nothing) and pcall(ParseEntityCategory, 'ueb1103'),
        'and ParseEntityCategory takes a text only')
    gate.done()
end)
