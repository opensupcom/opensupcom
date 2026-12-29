-- A shot leaves the muzzle its script names, so the second barrel of a twin gun and the other
-- tubes of a launcher fire too.
gate.want = 6
gate.ticks = 3000

local function site(w, d, water)
    for z = 40, 984 - d, 8 do
        for x = 40, 984 - w, 8 do
            local good = true
            for dz = 0, d, 4 do
                for dx = 0, w, 4 do
                    local ground, surface = GetTerrainHeight(x + dx, z + dz), GetSurfaceHeight(x + dx, z + dz)
                    if water then good = surface - ground >= 5
                    else good = surface == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1.5 end
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end
local function place(bp, army, x, z)
    return CreateUnitHPR(bp, army, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
end
-- Watches every shot of the unit's weapons: how far from the named bone it
-- starts, and how many different bones each weapon names.
local function watch(unit)
    local seen = { shots = 0, worst = 0, first = 0, bones = {} }
    for i = 1, unit:GetWeaponCount() do
        local weapon = unit:GetWeapon(i)
        local racks = weapon:GetBlueprint().RackBones
        local first = racks and racks[1] and racks[1].MuzzleBones and racks[1].MuzzleBones[1]
        local shipped = weapon.CreateProjectile
        weapon.CreateProjectile = function(self, bone)
            local shot = shipped(self, bone)
            local at = shot:GetPosition()
            local off = VDist3(at, unit:GetPosition(bone))
            seen.shots = seen.shots + 1
            seen.worst = math.max(seen.worst, off)
            seen.first = math.max(seen.first, VDist3(unit:GetPosition(first), unit:GetPosition(bone)))
            seen.bones[self.Label or i] = seen.bones[self.Label or i] or {}
            seen.bones[self.Label or i][bone] = true
            return shot
        end
    end
    return seen
end
local function most_bones(seen)
    local most = 0
    for _, bones in seen.bones do
        local n = 0
        for _ in bones do n = n + 1 end
        most = math.max(most, n)
    end
    return most
end

ForkThread(function()
    WaitTicks(1)
    local function judge(shooter, what)
        local seen = watch(shooter)
        WaitTicks(200)
        gate.row(seen.shots > 1 and most_bones(seen) > 1 and seen.first > 0.1,
            what .. ': ' .. seen.shots .. ' shots, one weapon names ' .. most_bones(seen)
            .. ' muzzles, up to ' .. seen.first .. ' apart')
        gate.row(seen.worst < 0.05, what .. ': the shot farthest from its muzzle starts ' .. seen.worst .. ' away')
        shooter:Destroy()
    end

    local x, z = site(40, 60, true)
    local target = place('ueb3102', 'ARMY_2', x + 20, z + 45)
    target:SetCanTakeDamage(false)
    judge(place('ues0201', 'ARMY_1', x + 20, z + 15), 'destroyer')
    target:Destroy()

    x, z = site(60, 40, false)
    target = place('ueb1101', 'ARMY_2', x + 35, z + 20)
    target:SetCanTakeDamage(false)
    judge(place('uel0202', 'ARMY_1', x + 20, z + 20), 'heavy tank')
    target:Destroy()

    local flyer = place('uea0107', 'ARMY_2', x + 45, z + 20)
    flyer:SetCanTakeDamage(false)
    flyer:SetFireState(1)
    ForkThread(function()
        while not flyer:BeenDestroyed() do
            IssueClearCommands({ flyer })
            IssueMove({ flyer }, { x + 45, GetSurfaceHeight(x + 45, z + 20), z + 20 })
            WaitTicks(10)
        end
    end)
    judge(place('ueb2304', 'ARMY_1', x + 20, z + 20), 'missile site')
    gate.done()
end)
