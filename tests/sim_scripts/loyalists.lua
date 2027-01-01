-- FAF's Loyalist sends tactical missiles back. Its script asks for the missile when it makes the
-- shot, and dies when that is gone, which costs the Loyalist this weapon for the rest of the match.
-- In the original the shot is made in the tick of OnFire, before anything moves (see beat_order),
-- so the missile is always there. Eight of them and four towers under the fire of 24 launchers.
--
-- Ours makes the shot a tick later, and some missiles have hit by then. Whoever mends that sets
-- `mended` to true.
local mended = false
gate.want = 4
gate.ticks = 6000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 8 do
                for dx = 0, size, 8 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 4
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x, z end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(96)
    for _, prop in GetReclaimablesInRect(Rect(x - 5, z - 5, x + 101, z + 101)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(20)
    local function place(id, army, dx, dz)
        local unit = CreateUnitHPR(id, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
        unit:SetCanBeKilled(false)
        return unit
    end
    local function weapon(unit, label)
        for i = 1, unit:GetWeaponCount() do
            if unit:GetWeapon(i):GetBlueprint().Label == label then return unit:GetWeapon(i) end
        end
        error('no ' .. label)
    end

    local sent, asked, gone, turned, launchers, loyalists = 0, 0, 0, 0, {}, {}
    for i = 0, 7 do
        local bot = place('url0303', 'ARMY_1', 24 + 6 * i, 78)
        local gun = weapon(bot, 'RedirectMissile')
        local make = gun.CreateProjectileAtMuzzle
        gun.CreateProjectileAtMuzzle = function(self, muzzle)
            asked = asked + 1
            loyalists[bot] = true
            local missile = self:GetCurrentTarget()
            if not missile then
                gone = gone + 1
                return nil
            end
            local fresh = not missile.IsRedirected
            make(self, muzzle)
            if fresh and missile.IsRedirected then turned = turned + 1 end
        end
    end
    for i = 0, 3 do place('urb4201', 'ARMY_1', 30 + 10 * i, 84) end
    for i = 0, 23 do
        local truck = place('uel0111', 'ARMY_2', 6 + 7 * math.mod(i, 12), 24 + 6 * math.floor(i / 12))
        local rack = truck:GetWeapon(1)
        local make = rack.CreateProjectileAtMuzzle
        rack.CreateProjectileAtMuzzle = function(self, muzzle)
            sent = sent + 1
            launchers[truck] = true
            return make(self, muzzle)
        end
        IssueAttack({ truck }, Vector(x + 24 + 2 * i, GetSurfaceHeight(x + 24 + 2 * i, z + 78), z + 78))
    end
    WaitTicks(4000)

    gate.row(table.getsize(launchers) == 24, sent .. ' missiles were sent, by ' .. table.getsize(launchers) .. ' of 24 launchers')
    gate.row(table.getsize(loyalists) == 8, table.getsize(loyalists) .. ' of 8 Loyalists fired at them, ' .. asked .. ' times')
    gate.row(turned > 0, turned .. ' were sent back')
    if mended then
        gate.row(asked > 0 and gone == 0, 'holds: ' .. gone .. ' of ' .. asked .. ' were gone when a Loyalist made its shot')
    else
        gate.row(gone > 0, 'not yet: ' .. gone .. ' of ' .. asked .. ' were gone when a Loyalist made its shot')
    end
    gate.done()
end)
