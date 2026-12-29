-- Engineers that guard a commander before its upgrade is ordered help as much as those that are
-- told to guard it afterwards, and pay for it. What a guard finds to do it begins on its next
-- tick (exe 0x0061b20d to 0x0061b247), and a repair or a new building not before the arm points
-- there, within 15 degrees (0x00600604, 0x005fe66b; the arm 0x0063d060, 0x0063cf36). FAF's
-- engineers depend on it: ConstructionUnit.OnStartBuild turns away who is at an upgrade that
-- has made no progress yet.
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
    local function place(bp, dx, dz, heading)
        local at = spot(dx, dz)
        return CreateUnitHPR(bp, 'ARMY_1', at[1], at[2], at[3], 0, heading or 0, 0)
    end
    place('ueb1105', 60, 60)
    place('ueb1106', 60, 56)
    WaitTicks(60)
    local function within(ticks, test)
        for tick = 1, ticks do
            if test() then return tick end
            WaitTicks(1)
        end
    end
    local function near(a, b) return math.abs(a - b) <= 0.03 * math.max(math.abs(a), math.abs(b)) end

    -- The commander has worked before, as in every match: then it has the means for the
    -- first beat of its upgrade (Unit::settle_share).
    local plants = { uel = 'ueb1101', url = 'urb1101', ual = 'uab1101', xsl = 'xsb1101' }
    local function upgrade(side, first)
        local acu = place(side .. '0001', 10, 20)
        local helpers = {}
        for i, tech in { '0105', '0208', '0309' } do table.insert(helpers, place(side .. tech, 15, 14 + 4 * i)) end
        WaitTicks(5)
        acu:SetBuildRate(50)
        IssueBuildMobile({ acu }, spot(4, 20), plants[side], {})
        within(300, function() return table.getn(acu:GetCommandQueue()) == 0 end)
        WaitTicks(5)
        for _, unit in GetUnitsInRect(Rect(x + 2, z + 18, x + 6, z + 22)) or {} do
            if unit ~= acu then unit:Destroy() end
        end
        for _, unit in helpers do unit:SetBuildRate(10) end
        acu:SetBuildRate(10)
        if first == 'before' then
            IssueGuard(helpers, acu)
            WaitTicks(30)
        end
        IssueScript({ acu }, { TaskName = 'EnhanceTask', Enhancement = 'AdvancedEngineering' })
        if first == 'after' then
            WaitTicks(10)
            IssueGuard(helpers, acu)
        end
        WaitTicks(60)
        local done, pays, lit = acu.WorkProgress, 0, 0
        WaitTicks(40)
        for _, unit in helpers do
            pays = pays + unit:GetConsumptionPerSecondEnergy()
            if gate.effects(unit)[1] or unit.BuildBots then lit = lit + 1 end
        end
        local pace, own = (acu.WorkProgress - done) / 40, acu:GetConsumptionPerSecondEnergy()
        acu:Destroy()
        for _, unit in helpers do unit:Destroy() end
        WaitTicks(3)
        return pace, pays / own, lit
    end
    for _, side in { 'uel', 'url', 'ual', 'xsl' } do
        local alone = upgrade(side, 'nobody')
        local after, paid_after = upgrade(side, 'after')
        local before, paid, lit = upgrade(side, 'before')
        row(near(after, 4 * alone) and near(before, after), side .. ': the upgrade goes ' .. before / alone
            .. ' times as fast with three that were there before, and ' .. after / alone .. ' with three told afterwards')
        row(near(paid, 3) and near(paid, paid_after) and lit == 3, side .. ': they pay ' .. paid .. ' times what the commander does, told afterwards '
            .. paid_after .. ', and ' .. lit .. ' have effects')
    end

    -- When its script hears of the arm and of the beginning, and how far off its arm is then.
    local function off(unit, target)
        local p, q = unit:GetPosition(), target
        local arm = unit.BuildArmManipulator:GetHeadingPitch()
        local d = math.atan2(q[1] - p[1], q[3] - p[3]) - unit:GetHeading() - arm
        d = math.mod(d, 2 * math.pi)
        if d < 0 then d = d + 2 * math.pi end
        return math.min(d, 2 * math.pi - d) * 180 / math.pi
    end
    local function hears(unit, target)
        local told = {}
        local prepare, start = unit.OnPrepareArmToBuild, unit.OnStartBuild
        unit.OnPrepareArmToBuild = function(self)
            told.arm = told.arm or GetGameTick()
            return prepare(self)
        end
        unit.OnStartBuild = function(self, what, order)
            if not told.begin then
                told.begin = GetGameTick()
                told.off = self.BuildArmManipulator and off(self, target)
                told.state = self:IsUnitState('Building')
            end
            return start(self, what, order)
        end
        return told
    end
    for _, engineer in { 'uel0105', 'xsl0105' } do
        local unit = place(engineer, 20, 40)
        local ahead, behind = place('ueb1101', 20, 44), place('ueb1101', 20, 36)
        WaitTicks(5)
        ahead:SetHealth(ahead, 1)
        unit:SetBuildRate(200)
        IssueRepair({ unit }, ahead)
        within(200, function() return table.getn(unit:GetCommandQueue()) == 0 end)
        WaitTicks(60) -- and the arm goes home
        behind:SetHealth(behind, 1)
        local told = hears(unit, behind:GetPosition())
        local early
        IssueRepair({ unit }, behind)
        within(100, function()
            early = early or (told.arm and not told.begin and unit:IsUnitState('Repairing'))
            return told.begin
        end)
        row(told.begin and told.begin > told.arm and told.off <= 15.5 and not early, engineer .. ': it begins to mend what is behind it '
            .. tostring(told.begin and told.begin - told.arm) .. ' ticks after its arm is sent there, which is then '
            .. tostring(told.off) .. ' degrees off, and says so not before')
        within(200, function() return table.getn(unit:GetCommandQueue()) == 0 end)
        behind:Destroy()
        ahead:Destroy()
        WaitTicks(60)
        local at = spot(20.5, 36.5)
        told = hears(unit, at)
        IssueBuildMobile({ unit }, at, 'ueb1101', {})
        if engineer == 'xsl0105' then IssueClearCommands({ unit }) IssueBuildMobile({ unit }, at, 'xsb1101', {}) end
        local waits
        within(100, function()
            waits = waits or (told.arm and not told.begin and unit:IsUnitState('Building')
                and table.getn(GetUnitsInRect(Rect(at[1] - 1, at[3] - 1, at[1] + 1, at[3] + 1)) or {}) == 0)
            return told.begin
        end)
        row(told.begin and told.begin > told.arm and told.off <= 15.5 and waits, engineer .. ': a new building there '
            .. tostring(told.begin and told.begin - told.arm) .. ' ticks after, ' .. tostring(told.off) .. ' degrees off, and '
            .. (waits and 'the site is empty until then' or 'IT DOES NOT WAIT'))
        IssueClearCommands({ unit })
        for _, thing in GetUnitsInRect(Rect(x + 10, z + 30, x + 30, z + 50)) or {} do thing:Destroy() end
        WaitTicks(3)
    end

    -- Aeon engineers have no arm, and begin at once.
    local unit, hurt = place('ual0105', 20, 40), place('uab1101', 20, 36)
    WaitTicks(5)
    hurt:SetHealth(hurt, 1)
    local told = hears(unit, hurt:GetPosition())
    IssueRepair({ unit }, hurt)
    within(100, function() return told.begin end)
    row(not unit.BuildArmManipulator and told.begin == told.arm, 'who has no arm begins at once: '
        .. tostring(told.begin and told.begin - told.arm))
    gate.done()
end)
