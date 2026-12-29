-- For the log: the weapon of a gun, and its beams if they are wanted.
return function(global, with_beams)
    local gun = rawget(_G, global)
    local count = gun:GetWeaponCount() or 0
    local text = 'weapons=' .. count
    if count > 0 then
        local weapon = gun:GetWeapon(1)
        text = text .. ' label=' .. tostring(weapon.Label) ..
            ' target=' .. tostring(weapon:GetCurrentTarget() ~= nil)
        if with_beams then
            local beams = weapon.Beams
            text = text .. ' beams=' .. tostring(beams and table.getn(beams))
            if beams and beams[1] then text = text .. ' enabled=' .. tostring(beams[1].Beam:IsEnabled()) end
        end
    end
    return text
end
