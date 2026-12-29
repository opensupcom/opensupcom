-- The game's tree falls over when it is hit, and a prop that is destroyed has its script's
-- OnDestroy called. FAF's tree sets self.Dead there and asks for it on every later hit.
gate.want = 5
gate.ticks = 200

ForkThread(function()
    WaitTicks(1)
    local x, z = ArmyBrains[1]:GetArmyStartPos()
    local kind
    for id, bp in __blueprints do
        if bp.ScriptModule == '/lua/proptree.lua' and bp.ScriptClass == 'Tree' and string.find(id, '/trees/')
            and not (kind and kind < id) then
            kind = id
        end
    end
    local function plant(dx)
        return CreatePropHPR(kind, x + dx, GetSurfaceHeight(x + dx, z + 50), z + 50, 0, 0, 0)
    end
    local function upright(tree)
        local q = tree:GetOrientation()
        return math.abs(q[1]) + math.abs(q[3]) < 0.0001
    end
    local tree = plant(50)
    gate.row(upright(tree), kind .. ' stands')
    tree:OnDamage(nil, 0, { 1, 0, 0 }, 'Force')
    WaitTicks(3)
    gate.row(not upright(tree), 'and falls when it is hit')

    local other, called = plant(70), 0
    local shipped = other.OnDestroy
    other.OnDestroy = function(self)
        called = called + 1
        return shipped(self)
    end
    other:Destroy()
    WaitTicks(1)
    gate.row(called == 1, 'OnDestroy was called ' .. called .. ' times')
    gate.row(other:BeenDestroyed(), 'and it is gone')
    local forks, fork = 0, ForkThread
    ForkThread = function(...)
        forks = forks + 1
        return fork(unpack(arg))
    end
    local ok, why = pcall(function()
        other:OnDamage(nil, 0, { 1, 0, 0 }, 'Force')
        other:OnDamage(nil, 5, { 1, 0, 0 }, 'Fire')
    end)
    ForkThread = fork
    gate.row(ok and forks == 0, 'a hit on it does nothing: ' .. tostring(why or forks))
    gate.done()
end)
