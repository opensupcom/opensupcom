-- What gate_watch_damage has noted, and whether the gun has a target.
local armed = (__osc_pd3:GetWeaponCount() or 0) > 0
local seen = __osc_sd
return 'targeted=' .. (armed and tostring(__osc_pd3:GetWeapon(1):GetCurrentTarget() ~= nil) or 'no') ..
    ' onDamageEnter=' .. seen.enter .. ' onDamageReturned=' .. seen.ret .. ' adjustHealthCalls=' .. seen.adj ..
    ' lastAmount=' .. tostring(seen.amt) .. ' lastDelta=' .. tostring(seen.delta) ..
    ' damageType=' .. seen.dtype .. ' raised=' .. seen.err
