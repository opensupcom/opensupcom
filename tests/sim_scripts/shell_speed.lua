-- What chance adds to a shell's speed comes after its arc is solved (exe 0x006dd37f): a quick
-- one flies too far and a slow one falls short. The Mavor has such a speed; its other scatter
-- is switched off here.
gate.want = 2
gate.ticks = 9000

ForkThread(function()
    WaitTicks(1)
    local x, z, far = 200, 512, 600
    FlattenMapRect(x - 20, z - 20, 40, 40, 40)
    FlattenMapRect(x + far - 80, z - 30, 160, 60, 40)
    WaitTicks(5)
    local u = CreateUnitHPR('ueb2401', 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    local gun = u:GetWeapon(1)
    local bp = gun:GetBlueprint()
    gun:SetFiringRandomness(0)
    gun:ChangeRateOfFire(1)
    local brain = GetArmyBrain('ARMY_1')
    brain:GiveStorage('ENERGY', 1e7)
    local along, aside, left = {}, {}, 0
    local make = gun.CreateProjectileAtMuzzle
    gun.CreateProjectileAtMuzzle = function(self, muzzle)
        local shot = make(self, muzzle)
        if shot and not shot:BeenDestroyed() then
            left = left + 1
            local from = u:GetPosition()
            local impact = shot.OnImpact
            shot.OnImpact = function(self, what, who)
                local at = self:GetPosition()
                table.insert(along, at[1] - from[1])
                table.insert(aside, at[3] - from[3])
                left = left - 1
                return impact(self, what, who)
            end
        end
        return shot
    end
    IssueAttack({ u }, Vector(x + far, GetSurfaceHeight(x + far, z), z))
    for _ = 1, 8000 do
        brain:GiveResource('ENERGY', 1e6)
        WaitTicks(1)
        if table.getn(along) >= 16 then break end
    end
    local function spread(list)
        local n, sum, square = table.getn(list), 0, 0
        for _, v in list do sum = sum + v end
        for _, v in list do square = square + (v - sum / n) * (v - sum / n) end
        return math.sqrt(square / math.max(1, n - 1))
    end
    local n = table.getn(along)
    -- On level ground the way goes with the square of the speed.
    local wanted = 2 * far * bp.MuzzleVelocityRandom / bp.MuzzleVelocity
    gate.row(n >= 16 and spread(along) > wanted * 0.4 and spread(along) < wanted * 2, n .. ' shells sent ' .. far
        .. ' away scatter ' .. spread(along) .. ' in range, and ' .. wanted .. ' goes with their speeds')
    gate.row(n >= 16 and spread(aside) < 1, 'and ' .. spread(aside) .. ' to the sides')
    gate.done()
end)
