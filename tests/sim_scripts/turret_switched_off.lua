-- A turret whose aim is switched off while it points somewhere lets go of its bones, unless its
-- weapon states AimsStraightOnDisable: then it turns back to rest at its own speed (exe
-- 0x006378db). Scripts switch the aim off while a weapon unpacks.
gate.want = 2
gate.ticks = 4000

local CX, CZ, ground = 512, 512, 40

-- How far the bone points away from where the unit looks, in degrees.
local function off(unit, bone)
    local x, _, z = unit:GetBoneDirection(bone)
    return math.abs(math.atan2(x, z)) * 180 / math.pi
end

ForkThread(function()
    WaitTicks(1)
    for _, u in GetUnitsInRect(Rect(0, 0, 1024, 1024)) or {} do
        if not EntityCategoryContains(categories.COMMAND, u) then u:Destroy() end
    end
    for _, p in GetReclaimablesInRect(Rect(CX - 60, CZ - 60, CX + 60, CZ + 60)) or {} do p:Destroy() end
    FlattenMapRect(CX - 60, CZ - 60, 200, 120, ground)
    WaitTicks(2)
    for _, id in { 'uel0304', 'url0304' } do
        local gun = CreateUnitHPR(id, 'ARMY_1', CX, ground, CZ, 0, 0, 0)
        local weapon
        for i = 1, gun:GetWeaponCount() do
            local bp = gun:GetWeapon(i):GetBlueprint()
            if not weapon and bp.AimsStraightOnDisable and bp.TurretBoneYaw then weapon = gun:GetWeapon(i) end
        end
        local bp = weapon:GetBlueprint()
        local foe = CreateUnitHPR('ueb1101', 'ARMY_2', CX + (bp.MinRadius or 0) + 15, ground, CZ, 0, 0, 0)
        foe:SetMaxHealth(1e7)
        foe:SetHealth(foe, 1e7)
        IssueAttack({ gun }, foe)
        local turned = 0
        for _ = 1, 400 do
            WaitTicks(1)
            turned = off(gun, bp.TurretBoneYaw)
            if turned > 60 then break end
        end
        weapon.AimControl:SetEnabled(false)
        local last, jump, ends = turned, 0, turned
        for _ = 1, 400 do
            WaitTicks(1)
            ends = off(gun, bp.TurretBoneYaw)
            jump = math.max(jump, last - ends)
            last = ends
            if ends < 1 then break end
        end
        gate.row(turned > 60 and ends < 1 and jump <= bp.TurretYawSpeed / 10 + 1,
            string.format('%s: from %.0f degrees back to %.0f, by %.1f a tick at most; its speed is %.1f', id, turned, ends, jump, bp.TurretYawSpeed / 10))
        gun:Destroy()
        foe:Destroy()
        WaitTicks(5)
    end
    gate.done()
end)
