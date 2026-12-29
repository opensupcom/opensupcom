-- A unit's script hears of its health each time that passes a quarter of the maximum, and makes
-- the unit smoke. What is damaged while it is being built stays damaged, whoever builds it,
-- also when it is finished.
gate.want = 18
gate.ticks = 6000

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
            if good then return x, z end
        end
    end
    error('no site')
end
local function place(bp, x, z)
    return CreateUnitHPR(bp, 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end
local function quarter(unit) return math.floor(unit:GetHealth() / unit:GetMaxHealth() * 4) / 4 end
-- What the unit's script is told from here on.
local function listen(unit)
    local heard, shipped = {}, unit.OnHealthChanged
    unit.OnHealthChanged = function(self, new, old)
        table.insert(heard, old .. '>' .. new)
        return shipped(self, new, old)
    end
    return heard
end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    brain:GiveStorage('Mass', 100000)
    brain:GiveStorage('Energy', 1000000)
    brain:GiveResource('Mass', 100000)
    brain:GiveResource('Energy', 1000000)
    local x, z = site(64)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 69, z + 69)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    local gunner = place('uel0201', x + 60, z + 60)

    -- Down in steps of a ninth, then up.
    local tank = place('uel0201', x + 50, z + 60)
    WaitTicks(2)
    tank:SetRegenRate(0)
    local heard, due, max = listen(tank), {}, tank:GetMaxHealth()
    local function step(act)
        local was = quarter(tank)
        act()
        if quarter(tank) ~= was then table.insert(due, was .. '>' .. quarter(tank)) end
    end
    local smoke = {}
    for i = 1, 8 do
        step(function() Damage(gunner, gunner:GetPosition(), tank, max / 9, 'Normal') end)
        smoke[i] = tank.DamageEffectsBag and table.getn(tank.DamageEffectsBag[1]) or 0
    end
    gate.row(table.getn(due) == 4 and table.concat(heard, ' ') == table.concat(due, ' '),
        'eight hits: told ' .. table.concat(heard, ' ') .. ', due ' .. table.concat(due, ' '))
    gate.row(smoke[1] == 0 and smoke[2] == 0 and smoke[3] > 0,
        'it smokes from three quarters down: ' .. table.concat(smoke, ' '))
    step(function() tank:AdjustHealth(tank, 2 * max) end)
    gate.row(tank:GetHealth() == max and heard[5] == '0>1' and table.getn(heard) == 5,
        'more than it can hold: ' .. tank:GetHealth() .. ' of ' .. max .. ', told ' .. tostring(heard[5]))
    step(function() tank:SetHealth(tank, max / 10) end)
    gate.row(heard[6] == '1>0', 'set to a tenth: told ' .. tostring(heard[6]))
    tank:SetRegenRate(max / 2)
    WaitTicks(25)
    gate.row(tank:GetHealth() == max and table.concat(heard, ' ', 7) == '0>0.25 0.25>0.5 0.5>0.75 0.75>1',
        'as it heals by itself: ' .. table.concat(heard, ' ', 7))
    tank:SetHealth(tank, max / 2)
    tank:Kill()
    local left = tank:GetHealth()
    tank:AdjustHealth(tank, max / 4)
    gate.row(tank:GetHealth() == left, 'the dead do not heal: ' .. left .. ', ' .. tank:GetHealth())

    -- A power generator that takes a hit of a fifth halfway.
    local function build(row, how)
        local bx, bz = x + 10.5, z + 10.5 + row * 16
        local builder, other = place('uel0105', bx - 4, bz), place('uel0105', bx + 4, bz)
        WaitTicks(3)
        IssueBuildMobile({ builder }, { bx, GetSurfaceHeight(bx, bz), bz }, 'ueb1101', {})
        for _ = 1, 100 do
            if builder.UnitBeingBuilt then break end
            WaitTicks(1)
        end
        local target = builder.UnitBeingBuilt
        local full, at_end = target:GetMaxHealth()
        local shipped = target.OnStopBeingBuilt
        target.OnStopBeingBuilt = function(self, who, layer)
            at_end = self:GetHealth()
            return shipped(self, who, layer)
        end
        if how == 'assisted' then IssueGuard({ other }, builder) end
        for _ = 1, 600 do
            if target:GetFractionComplete() > 0.4 then break end
            WaitTicks(1)
        end
        if how == 'repaired' then
            IssueClearCommands({ builder })
            IssueRepair({ other }, target)
            WaitTicks(3)
        end
        -- What it lacks beside the part that is not built yet.
        local function lacks() return 1 + target:GetFractionComplete() * full - target:GetHealth() end
        local before = lacks()
        Damage(gunner, gunner:GetPosition(), target, full / 5, 'Structure')
        local hit, share = lacks(), target:GetFractionComplete()
        WaitTicks(20)
        gate.row(math.abs(before) < 1 and hit > full / 10, how .. ': the hit took ' .. hit .. ' of ' .. full)
        gate.row(target:GetFractionComplete() > share and target:GetFractionComplete() < 1 and math.abs(lacks() - hit) < 1,
            how .. ': from ' .. share .. ' to ' .. target:GetFractionComplete() .. ' it still lacks ' .. lacks())
        for _ = 1, 900 do
            if at_end then break end
            WaitTicks(1)
        end
        gate.row(at_end and target:GetFractionComplete() == 1, how .. ': it is finished')
        gate.row(at_end and math.abs(full - at_end - hit) <= 2, how .. ': with ' .. tostring(at_end) .. ' of ' .. full)
        builder:Destroy()
        other:Destroy()
    end
    build(0, 'alone')
    build(1, 'assisted')
    build(2, 'repaired')
    gate.done()
end)
