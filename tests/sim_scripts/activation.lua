-- The Monkeylord and the Megalith stand up when they are finished: their script plays an
-- animation and waits its duration times GetRate(). Then they can be selected.
gate.want = 4
gate.ticks = 3000

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    brain:GiveStorage('Mass', 1000000)
    brain:GiveStorage('Energy', 10000000)
    local sx, sz = brain:GetArmyStartPos()
    for _, id in { 'url0402', 'xrl0403' } do
        local site
        for d = 24, 100, 4 do
            for e = -40, 40, 8 do
                if not site and GetSurfaceHeight(sx + d, sz + e) == GetTerrainHeight(sx + d, sz + e)
                    and brain:CanBuildStructureAt('ueb0101', { sx + d, 0, sz + e }) then site = { sx + d, GetSurfaceHeight(sx + d, sz + e), sz + e } end
            end
        end
        local builder = CreateUnitHPR('url0309', 'ARMY_1', site[1] - 10, GetSurfaceHeight(site[1] - 10, site[3]), site[3], 0, 0, 0)
        builder:SetBuildRate(20000)
        IssueBuildMobile({ builder }, site, id, {})
        local unit, unselectable
        for _ = 1, 300 do
            if not unit and builder.UnitBeingBuilt then
                unit = builder.UnitBeingBuilt
                local shipped = unit.SetUnSelectable
                unit.SetUnSelectable = function(self, flag) unselectable = flag return shipped(self, flag) end
            end
            if unselectable then break end
            brain:GiveResource('Mass', 1000000)
            brain:GiveResource('Energy', 10000000)
            WaitTicks(1)
        end
        local had = unit and unit.AnimationManipulator
        local rate = had and had:GetRate()
        gate.row(had and rate == 1 and unselectable, id .. ' is built (' .. (unit and unit:GetFractionComplete() or 0) .. ') and plays its animation at the rate it was given: ' .. tostring(rate))
        local wait = had and had:GetAnimationDuration() * 10 + 20 or 0
        WaitTicks(math.floor(wait))
        gate.row(unselectable == false, 'and when that is over, after ' .. wait .. ' ticks at most, it can be selected')
        if unit then unit:Destroy() end
        builder:Destroy()
        WaitTicks(2)
    end
    gate.done()
end)
