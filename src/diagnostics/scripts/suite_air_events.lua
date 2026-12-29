-- What suite_air_watch.lua has seen: how many aircraft there are, how many reached TopSpeed, how
-- many have effects for it and how many of these got them, how many events `Moving` there were, and
-- a text for the log.
local aircraft, top_speed, qualifying, with_effects, moving = 0, 0, 0, 0, 0
for _, seen in pairs(__am_ev) do
    aircraft = aircraft + 1
    if seen.TopSpeed > 0 then top_speed = top_speed + 1 end
    moving = moving + seen.Moving
    if seen.qualifies then
        qualifying = qualifying + 1
        if seen.bag > 0 then with_effects = with_effects + 1 end
    end
end

local detail = ''
for _, unit in pairs(__am) do
    local seen = __am_ev[unit:GetEntityId()]
    detail = detail .. ' ' .. unit:GetUnitId() .. '(C' .. seen.Cruise .. ',T' .. seen.TopSpeed
        .. ',S' .. seen.Stopping .. ',X' .. seen.Stopped .. ',q=' .. tostring(seen.qualifies)
        .. ',bag=' .. seen.bag .. ')'
end
return aircraft, top_speed, qualifying, with_effects, moving, detail
