-- An animation that has played out plays back when it is given a negative rate, and whoever
-- waits for it waits that long. Artillery that packs its gun, doors that close and pads that
-- come down are made of this.
gate.want = 4
gate.ticks = 1200

ForkThread(function()
    WaitTicks(60)
    local at = ArmyBrains[1]:GetListOfUnits(categories.COMMAND, false)[1]:GetPosition()
    local gun = CreateUnitHPR('uel0304', 'ARMY_1', at[1] + 15, at[2], at[3] + 15, 0, 0, 0)
    local animator = CreateAnimator(gun)
    gate.row(not WaitFor(animator), 'waiting for one with nothing to play is over at once')
    animator:PlayAnim('/units/uel0304/uel0304_aactivate.sca'):SetRate(1)
    local length = animator:GetAnimationDuration() * 10
    local function lasts()
        local from = GetGameTick()
        WaitFor(animator)
        return GetGameTick() - from
    end
    local out = lasts()
    gate.row(length > 5 and math.abs(out - length) <= 2 and animator:GetAnimationFraction() == 1,
        'played out in ' .. out .. ' ticks, it is ' .. length .. ' long')
    animator:SetRate(-1)
    local back = lasts()
    gate.row(math.abs(back - out) <= 2 and animator:GetAnimationFraction() == 0, 'and back in ' .. back)
    animator:SetRate(1)
    WaitTicks(3)
    animator:SetRate(0)
    local halted = lasts()
    gate.row(halted <= 1 and animator:GetAnimationFraction() < 1, 'one that is halted is not waited for: ' .. halted)
    gate.done()
end)
