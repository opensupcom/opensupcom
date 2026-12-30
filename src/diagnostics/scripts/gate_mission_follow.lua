-- The camera is to follow an aircraft in so many seconds, and the aircraft is gone after half of
-- them. osc_followed becomes the seconds that a script waited for it.
return function(seconds)
    rawset(_G, 'osc_followed', false)
    ForkThread(function()
        local at = ScenarioInfo.PlayerCDR:GetPosition()
        local plane = CreateUnitHPR('uea0203', 1, at[1], at[2] + 10, at[3], 0, 0, 0)
        local camera = import('/lua/simcamera.lua').SimCamera('WorldCamera')
        ForkThread(function() WaitSeconds(seconds / 2) plane:Destroy() end)
        local since = GetGameTick()
        camera:TrackEntities({ plane }, 40, seconds)
        camera:WaitFor()
        rawset(_G, 'osc_followed', (GetGameTick() - since) / 10)
        camera:RevertRotation()
    end)
end
