-- A slider moves a bone to its goal at its speed. A speed of 0 or less puts it there at once:
-- so guns recoil, and vanilla's Aeon and Seraphim buildings come out of the ground. Its numbers
-- are the model's, or ogrids by SetWorldUnits.
gate.want = 8
gate.ticks = 3500

local function apart(a, b) return VDist3(a, b) end

ForkThread(function()
    WaitTicks(60)
    local at = ArmyBrains[1]:GetListOfUnits(categories.COMMAND, false)[1]:GetPosition()
    local function place(bp, army, dx, dz)
        local x, z = at[1] + dx, at[3] + dz
        return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    end
    local unit = place('uel0001', 'ARMY_1', 15, 15)
    local scale = unit:GetBlueprint().Display.UniformScale
    WaitTicks(20)
    local function lasts(what)
        local from = GetGameTick()
        WaitFor(what)
        return GetGameTick() - from
    end
    local function moved(from) return apart(from, unit:GetPosition('Torso')) end
    local rest = table.copy(unit:GetPosition('Torso'))

    local slider = CreateSlider(unit, 'Torso')
    slider:SetGoal(0, 0, 40)
    slider:SetSpeed(-1)
    local ticks = lasts(slider)
    gate.row(ticks <= 1 and math.abs(moved(rest) - 40 * scale) < 0.01,
        'at a speed below 0 it is there after ' .. ticks .. ' ticks, 40 of the model away: ' .. moved(rest))
    slider:SetGoal(0, 0, 0)
    slider:SetSpeed(20)
    ticks = lasts(slider)
    gate.row(math.abs(ticks - 20) <= 1 and moved(rest) < 0.01, 'and back at 20 a second in ' .. ticks)

    slider:SetWorldUnits(true)
    slider:SetGoal(0, 0, 3)
    slider:SetSpeed(2)
    ticks = lasts(slider)
    gate.row(math.abs(ticks - 15) <= 1 and math.abs(moved(rest) - 3) < 0.01,
        'three ogrids at two a second: ' .. moved(rest) .. ' in ' .. ticks)
    slider:Destroy()
    WaitTicks(2)
    local whole = CreateSlider(unit, 'Torso', 0, 2, 0, -1, true)
    WaitTicks(2)
    gate.row(math.abs(moved(rest) - 2) < 0.01, 'the same in one call, up: ' .. moved(rest))
    whole:Destroy()
    WaitTicks(2)
    gate.row(moved(rest) < 0.01, 'without it the bone is in its place')

    -- A real gun, shooting at a building: its barrel jumps back and comes again.
    local gun = place('ueb2301', 'ARMY_1', 30, 30)
    local target = place('ueb1101', 'ARMY_2', 30, 55)
    target:SetCanTakeDamage(false)
    local bp = gun:GetBlueprint()
    local far = math.abs(bp.Weapon[1].RackRecoilDistance) * bp.Display.UniformScale
    IssueAttack({ gun }, target)
    WaitTicks(100) -- to aim
    local bone = bp.Weapon[1].RackBones[1].RackBone
    local places, largest, back = {}, 0, 0
    for k = 1, 60 do
        places[k] = table.copy(gun:GetPosition(bone))
        WaitTicks(1)
    end
    for k = 2, 60 do
        for j = 1, k - 1 do largest = math.max(largest, apart(places[j], places[k])) end
        if apart(places[k], places[k - 1]) > far * 0.9 then back = back + 1 end
    end
    gate.row(math.abs(largest - far) < 0.02, 'its barrel goes back by ' .. largest .. ', the blueprint says ' .. far)
    gate.row(back >= 1, 'in one tick, ' .. back .. ' times')

    -- The Fatboy has such a slider at -1 under what it builds, and waits for it (vanilla's
    -- UEL0401_script.lua). In FAF a unit that hangs on it does the building
    -- (ExternalFactoryComponent).
    local fatboy = place('uel0401', 'ARMY_1', -30, 30)
    WaitTicks(5)
    local hall = fatboy.ExternalFactory or fatboy
    local brain = fatboy:GetAIBrain()
    brain:GiveStorage('MASS', 1e5)
    brain:GiveStorage('ENERGY', 1e6)
    hall:SetBuildRate(200)
    IssueBuildFactory({ hall }, 'uel0201', 2)
    local made, out = {}, 0
    local from = GetGameTick()
    repeat
        WaitTicks(5)
        brain:GiveResource('MASS', 1e4)
        brain:GiveResource('ENERGY', 1e5)
        made, out = brain:GetListOfUnits(categories.uel0201, false), 0
        for _, tank in made do
            if tank:GetFractionComplete() == 1 and tank:GetParent() == tank then out = out + 1 end
        end
    until (out == 2 and table.getn(hall:GetCommandQueue()) == 0) or GetGameTick() - from > 1500
    gate.row(out == 2 and table.getn(hall:GetCommandQueue()) == 0,
        'a Fatboy builds two tanks in a row: ' .. out .. ' are out after ' .. GetGameTick() - from .. ' ticks')
    gate.done()
end)
