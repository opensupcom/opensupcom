-- Who is not at work has no build beam, and who is at work has the ends of its beams at what it
-- works on. Engineers that guard a hurt commander mend it when its upgrade is over. A repair
-- ends as soon as its target has moved (exe 0x005fff3f, FAF 0x005f946f, Moho 0x101e4e00). The
-- scripts count on that: some ask for the place only once, when the work begins.
gate.want = 0
gate.ticks = 9000
local function row(ok, text)
    gate.want = gate.want + 1
    gate.row(ok, text)
end

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5
                    if not good then break end
                end
                if not good then break end
            end
            if good and not (GetUnitsInRect(Rect(x, z, x + size, z + size)) or {})[1] then return x, z end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(64)
    local brain = ArmyBrains[1]
    for i = 2, table.getn(ArmyBrains) do SetAlliance(1, i, 'Ally') end
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 70, z + 70)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    ForkThread(function()
        while true do
            brain:GiveResource('Mass', 100000)
            brain:GiveResource('Energy', 100000)
            WaitTicks(1)
        end
    end)
    local function spot(dx, dz) return { x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz } end
    local function place(bp, dx, dz)
        local at = spot(dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', at[1], at[2], at[3], 0, 0, 0)
    end
    place('ueb1105', 60, 60)
    place('ueb1106', 60, 56)
    WaitTicks(60)

    local function at_work(unit) return unit:IsUnitState('Repairing') or unit:IsUnitState('Building') end
    -- The beams of an engineer and of its build bots. A Cybran one has some: in FAF it keeps
    -- them, and in vanilla it draws a line to each, and only they have beams that end at the
    -- work.
    local function is_bot(thing) return IsUnit(thing) and thing:GetBlueprint().BlueprintId == 'ura0001' end
    local function beams(unit)
        local all = {}
        local function from(entity)
            if entity:BeenDestroyed() then return end
            for _, fx in gate.effects(entity) do
                local to = fx.beam and GetEntityById(fx.to)
                if to then
                    fx.line = is_bot(to)
                    table.insert(all, fx)
                    if fx.line and to ~= entity then from(to) end
                end
            end
        end
        from(unit)
        for _, bot in unit.BuildBots or {} do from(bot) end
        return all
    end
    -- What the scripts take for the size of a thing, from its middle to a corner, and a
    -- step of the thing itself.
    local function size(thing)
        local bp = thing:GetBlueprint()
        return math.max(bp.SizeX or 1, bp.SizeZ or 1, bp.Physics.MeshExtentsX or 0, bp.Physics.MeshExtentsZ or 0) * 0.75 + 1
    end
    -- Looks at the engineers for some ticks, or until `test` says that it is enough.
    local seen
    local function watch(units, ticks, test)
        for tick = 1, ticks do
            WaitTicks(1)
            for _, unit in units do
                local focus = unit:GetFocusUnit()
                local n = 0
                for _, fx in beams(unit) do
                    n = n + 1
                    if at_work(unit) and focus and not fx.line then
                        local p = focus:GetPosition()
                        local far = VDist2(p[1], p[3], fx.x, fx.z)
                        seen.farthest = math.max(seen.farthest, far)
                        if far > size(focus) then seen.astray = seen.astray + 1 end
                    end
                end
                if n > 0 and at_work(unit) then seen.lit = seen.lit + 1 end
                if n > 0 and not at_work(unit) then seen.idle = seen.idle + 1 end
            end
            if test and test() then return tick end
        end
    end
    local function look_anew() seen = { lit = 0, idle = 0, astray = 0, farthest = 0 } end
    local function verdict(what)
        row(seen.lit > 0 and seen.idle == 0 and seen.astray == 0, what .. ': beams for ' .. seen.lit .. ' ticks, '
            .. seen.idle .. ' of nobody at work, ' .. seen.astray .. ' astray, the farthest end ' .. seen.farthest .. ' off')
    end
    local function all(units, test)
        return function()
            for _, unit in units do if not test(unit) then return false end end
            return true
        end
    end
    local function lit(unit)
        if not at_work(unit) then return false end
        for _, fx in beams(unit) do if not fx.line then return true end end
        return false
    end
    local function dark(unit) return not beams(unit)[1] and not at_work(unit) end

    for _, side in { 'uel', 'url', 'ual', 'xsl' } do
        for _, way in { 'done', 'taken back' } do
            local what = side .. ', an upgrade ' .. way
            local acu = place(side .. '0001', 10, 20)
            local helpers = { place(side .. '0105', 15, 20), place(side .. '0309', 10, 26) }
            WaitTicks(10)
            look_anew()
            acu:SetHealth(acu, acu:GetMaxHealth() * 0.5)
            IssueScript({ acu }, { TaskName = 'EnhanceTask', Enhancement = 'AdvancedEngineering' })
            watch(helpers, 12)
            IssueGuard(helpers, acu)
            local helped = watch(helpers, 60, all(helpers, lit))
            if way == 'done' then
                for _, unit in helpers do unit:SetBuildRate(200) end
            else
                IssueClearCommands({ acu })
                IssueClearCommands(helpers)
                IssueGuard(helpers, acu)
            end
            watch(helpers, 200, function() return not acu:IsUnitState('Enhancing') end)
            for _, unit in helpers do unit:SetBuildRate(1) end
            watch(helpers, 5)
            local mended = watch(helpers, 60, all(helpers, lit))
            row(helped and mended and acu:HasEnhancement('AdvancedEngineering') == (way == 'done'),
                what .. ': both help, and then both mend the commander')
            local from = acu:GetPosition()[1]
            IssueMove({ acu }, spot(45, 20))
            watch(helpers, 60, function() return acu:GetPosition()[1] ~= from end)
            local let_go = watch(helpers, 200, all(helpers, dark))
            local gone = acu:GetPosition()[1] - from
            row(let_go and let_go <= 3 and gone < 1, what .. ': it walks off, and they let go after ' .. tostring(let_go)
                .. ' ticks and ' .. gone .. ' of the way')
            local again = watch(helpers, 600, function() return acu:GetPosition()[1] - from > 30 and all(helpers, lit)() end)
            row(again and not acu:IsMoving(), what .. ': they mend it again where it stands, after ' .. tostring(again))
            verdict(what)
            acu:Destroy()
            for _, unit in helpers do unit:Destroy() end
            WaitTicks(3)
        end
    end

    -- An order to mend one that walks is over at once.
    local tank, medic = place('uel0201', 10, 40), place('uel0105', 14, 40)
    WaitTicks(5)
    look_anew()
    tank:SetHealth(tank, tank:GetMaxHealth() * 0.2)
    medic:SetBuildRate(0.01)
    IssueRepair({ medic }, tank)
    local began = watch({ medic }, 60, all({ medic }, lit))
    IssueMove({ tank }, spot(25, 40))
    watch({ medic }, 60)
    row(began and dark(medic) and table.getn(medic:GetCommandQueue()) == 0, 'an order to mend one that walks off ends')
    verdict('by an order')
    tank:Destroy()
    medic:Destroy()

    -- Help with the upgrade of an extractor, and with what a factory makes.
    local mex, helper = place('ueb1103', 10, 50), place('uel0105', 14, 50)
    WaitTicks(5)
    look_anew()
    IssueUpgrade({ mex }, 'ueb1202')
    watch({ helper }, 12)
    IssueGuard({ helper }, mex)
    began = watch({ helper }, 60, all({ helper }, lit))
    helper:SetBuildRate(400)
    local ended = watch({ helper }, 400, function() return mex:BeenDestroyed() end)
    watch({ helper }, 10)
    row(began and ended and dark(helper), 'an extractor is upgraded after ' .. tostring(ended) .. ' ticks, and nobody is at work')
    verdict('an extractor')
    helper:Destroy()

    -- A new thing stands in the middle of its factory until a script puts it on the pad, a
    -- tick later. That is a move like any other: a helper whose arm was ready at once lets
    -- go of it and takes it up again.
    for _, pair in { { 'ueb0101', 'uel0201' }, { 'ueb0102', 'uea0102' } } do
        local hall, what = unpack(pair)
        local maker = place(hall, 30, 45)
        helper = place('uel0105', 30, 52)
        WaitTicks(5)
        look_anew()
        local begins, stops, start, stop = 0, 0, helper.OnStartBuild, helper.OnStopBuild
        helper.OnStartBuild = function(self, thing, order)
            begins = begins + 1
            return start(self, thing, order)
        end
        helper.OnStopBuild = function(self, thing, order)
            stops = stops + 1
            return stop(self, thing, order)
        end
        IssueGuard({ helper }, maker)
        IssueBuildFactory({ maker }, what, 2)
        began = watch({ helper }, 200, all({ helper }, lit))
        helper:SetBuildRate(100)
        ended = watch({ helper }, 900, function() return table.getn(maker:GetCommandQueue()) == 0 end)
        watch({ helper }, 10)
        row(began and ended and dark(helper) and begins == stops and begins >= 2 and begins <= 4, hall .. ' has made two after '
            .. tostring(ended) .. ' ticks, the helper began ' .. begins .. ' times and ended ' .. stops .. ', and nobody is at work')
        verdict(hall)
        maker:Destroy()
        helper:Destroy()
        WaitTicks(3)
    end
    gate.done()
end)
