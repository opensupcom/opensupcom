-- The shell of the Aeon's heavy artillery strikes as often as its weapon says, and as far apart. Since FAF 3841 it
-- does that itself: it stays in what it has hit and drills, and flies on through a shield that breaks.
gate.want = 11
gate.ticks = 2000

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
    local x, z = site(160)
    for _, prop in GetReclaimablesInRect(Rect(x, z, x + 160, z + 160)) or {} do
        if IsProp(prop) then prop:Destroy() end
    end
    WaitTicks(20)
    local function place(id, army, dx, dz)
        return CreateUnitHPR(id, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local gun = place('uab2302', 'ARMY_1', 10, 10):GetWeapon(1)
    local bp = gun:GetBlueprint()
    local pulses, apart = bp.DoTPulses, math.floor(10 * bp.DoTTime / (bp.DoTPulses - 1) + 0.5)
    LOG(string.format('%s: %d strikes of %d, %d ticks apart', bp.ProjectileId, pulses, bp.Damage, apart))

    -- Notes when it is struck by the shell, and how hard.
    local function watch(thing)
        local strikes, on_damage = {}, thing.OnDamage
        thing.OnDamage = function(self, instigator, amount, vector, kind)
            if kind == bp.DamageType then table.insert(strikes, { tick = GetGameTick(), amount = amount }) end
            return on_damage(self, instigator, amount, vector, kind)
        end
        return strikes
    end
    -- One shell of that weapon straight down onto a place.
    local function drop(dx, dz)
        local shell = gun:CreateProjectileForWeapon(bp.RackBones[1].MuzzleBones[1])
        Warp(shell, Vector(x + dx, GetSurfaceHeight(x + dx, z + dz) + 60, z + dz))
        shell:SetVelocity(0, -40, 0)
        return shell
    end
    local function as_said(strikes)
        local text, good = '', table.getn(strikes) == pulses
        for i, strike in strikes do
            text = text .. ' ' .. strike.amount .. ' at ' .. strike.tick
            good = good and strike.amount == bp.Damage and
                math.abs(strike.tick - strikes[1].tick - (i - 1) * apart) <= 1
        end
        return good, text
    end
    local function errors()
        local all = gate.errors()
        return table.getn(all) == 0, table.concat(all, '\n')
    end
    gate.errors() -- of the start of the game

    -- Into the ground beside a building.
    local plant = place('ueb1301', 'ARMY_2', 80, 30)
    plant:SetCanBeKilled(false)
    local strikes = watch(plant)
    local shell = drop(80, 30 + plant:GetBlueprint().SizeZ / 2 + bp.DamageRadius / 2)
    WaitTicks(80 + apart * pulses)
    local good, text = as_said(strikes)
    gate.row(good, 'in the ground beside a building:' .. text)
    gate.row(IsDestroyed(shell), 'the shell is gone afterwards')
    local quiet, said = errors()
    gate.row(quiet, 'no script complains about the shell in the ground ' .. said)

    -- Into a shield that holds.
    local tower = place('xsb4301', 'ARMY_2', 80, 100)
    local below = place('ueb1101', 'ARMY_2', 84, 108)
    WaitTicks(60)
    local shield = tower.MyShield
    shield:SetHealth(shield, shield:GetMaxHealth())
    gate.row(shield:GetMaxHealth() > pulses * bp.Damage, 'the shield can stand ' .. pulses .. ' strikes: ' .. shield:GetMaxHealth())
    strikes = watch(shield)
    local under = watch(below)
    shell = drop(80, 100)
    WaitTicks(80 + apart * pulses)
    good, text = as_said(strikes)
    gate.row(good, 'in a shield:' .. text)
    gate.row(table.getn(under) == 0 and shield:IsUp(), 'which holds, and nothing beneath is hurt')
    gate.row(IsDestroyed(shell), 'the shell is gone afterwards')
    quiet, said = errors()
    gate.row(quiet, 'no script complains about the shell in the shield ' .. said)

    -- Into one that breaks at once. The older shell stays outside; the newer one goes on, does no harm where it comes to
    -- rest, and strikes there when the time has come.
    shield:SetHealth(shield, bp.Damage / 2)
    strikes, under = watch(shield), watch(tower)
    shell = drop(80, 100)
    local goes_on = shell.PassTimeoutThread ~= nil
    WaitTicks(80 + apart * pulses)
    gate.row(strikes[1] and not shield:IsUp(), 'a weak shield breaks')
    local hit = under[1]
    gate.row(not goes_on or hit and table.getn(under) == pulses - 1 and hit.amount == bp.Damage and
        math.abs(hit.tick - strikes[1].tick - apart) <= 1, 'the newer shell goes through it: ' ..
        tostring(goes_on) .. ', ' .. (hit and hit.amount .. ' after ' .. hit.tick - strikes[1].tick or 'nothing'))
    quiet, said = errors()
    gate.row(quiet, 'no script complains about the shell that goes on ' .. said)
    gate.done()
end)
