-- For the log: whether the target of the gun can be damaged at all, and whether it has a shield.
local gun, target = __osc_pd2, __osc_tgt2
local function answer(question)
    local ran, value = pcall(question)
    return (ran and '' or 'ERR:') .. tostring(value)
end
return 'pdArmy=' .. tostring(gun:GetArmy()) .. ' tgtArmy=' .. tostring(target:GetArmy()) ..
    ' pdComplete=' .. tostring(gun:GetFractionComplete()) .. ' armies=' .. table.getn(ArmyBrains) ..
    ' focus=' .. tostring(GetFocusArmy()) .. ' canTake=' .. tostring(target.CanTakeDamage) ..
    ' shieldType=' .. answer(function() return target:GetShieldType() end) ..
    ' shieldOn=' .. answer(function() return target:ShieldIsOn() end) ..
    ' maxHP=' .. answer(function() return target:GetMaxHealth() end) .. ' onDamage=' .. type(target.OnDamage) ..
    ' doTake=' .. type(target.DoTakeDamage) .. ' adjHP=' .. type(target.AdjustHealth) ..
    ' tgtComplete=' .. tostring(target:GetFractionComplete())
