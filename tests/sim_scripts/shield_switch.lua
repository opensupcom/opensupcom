-- The player's shield button is a script bit. The engine tells the unit's script when it
-- changes, the script switches the shield, and the shield decides who is hit.
gate.want = 10
gate.ticks = 3000

local function site(size)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground = GetTerrainHeight(x + dx, z + dz)
                    good = GetSurfaceHeight(x + dx, z + dz) == ground and math.abs(ground - GetTerrainHeight(x, z)) < 1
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
    local brain = ArmyBrains[1]
    brain:GiveStorage('Energy', 1000000)
    brain:GiveResource('Energy', 1000000)
    local x, z = site(64)
    for _, thing in GetReclaimablesInRect(Rect(x - 10, z - 10, x + 74, z + 74)) or {} do
        if thing.Destroy then thing:Destroy() end
    end
    local marker = import('/lua/sim/VizMarker.lua').VizMarker({ X = x + 32, Z = z + 32, Radius = 60,
        LifeTime = -1, Army = 2, Omni = false, Radar = false, Vision = true, WaterVision = true })
    local function place(bp, army, dx, dz)
        return CreateUnitHPR(bp, army, x + dx, GetSurfaceHeight(x + dx, z + dz), z + dz, 0, 0, 0)
    end
    local dome = place('ueb4202', 'ARMY_1', 32, 40)
    dome:SetRegenRate(0)
    WaitTicks(30)
    local shield = dome.MyShield
    gate.row(shield ~= nil and shield:IsOn() and dome:GetScriptBit('RULEUTC_ShieldToggle'),
        'a shield generator starts with its shield, and its button, on')
    gate.row(dome:TestToggleCaps('RULEUTC_ShieldToggle') and not dome:TestToggleCaps('RULEUTC_CloakToggle'),
        'it has that button and not another')

    local gunner = place('ueb2101', 'ARMY_2', 32, 40 - dome:GetBlueprint().Defense.Shield.ShieldSize / 2 - 6)
    gunner:SetCanTakeDamage(false)
    local function fire_for(ticks)
        local body, cover = dome:GetHealth(), shield:GetHealth()
        WaitTicks(ticks)
        return body - dome:GetHealth(), cover - shield:GetHealth()
    end
    local body, cover = 0, 0
    for _ = 1, 40 do
        local b, c = fire_for(5)
        body, cover = body + b, math.max(cover, c)
    end
    gate.row(cover > 0 and body == 0, 'shots from outside: the shield loses ' .. cover .. ', the building ' .. body)
    gate.row(math.abs(dome:GetShieldRatio() - shield:GetHealth() / shield:GetMaxHealth()) < 0.01,
        'the bar shows it: ' .. dome:GetShieldRatio())

    dome:SetScriptBit('RULEUTC_ShieldToggle', false)
    WaitTicks(3)
    gate.row(not dome:GetScriptBit('RULEUTC_ShieldToggle') and not shield:IsOn(), 'the button switches it off')
    gate.row(not dome:ShieldIsOn(), 'and the unit says so')
    body = 0
    for _ = 1, 100 do
        body = body + fire_for(2)
        if body > 0 then break end
    end
    gate.row(body > 0 and not dome:IsDead(), 'the same shots hit the building now: ' .. body)
    gunner:Destroy()

    dome:ToggleScriptBit(0)
    for _ = 1, 600 do
        if shield:IsOn() then break end
        WaitTicks(1)
    end
    gate.row(dome:GetScriptBit(0) and shield:IsOn(), 'the button again: on')
    dome:RemoveToggleCap('RULEUTC_ShieldToggle')
    gate.row(not dome:TestToggleCaps('RULEUTC_ShieldToggle'), 'a button can be taken away')
    dome:AddToggleCap('RULEUTC_ShieldToggle')
    gate.row(dome:TestToggleCaps('RULEUTC_ShieldToggle'), 'and given back')
    marker:Destroy()
    gate.done()
end)
