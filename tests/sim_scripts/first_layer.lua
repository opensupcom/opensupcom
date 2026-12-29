-- A unit's script hears which layer it starts on, once, after OnPreCreate and before OnCreate,
-- with 'None' as the layer it leaves. FAF's scripts switch water vision off or on there.
gate.want = 4
gate.ticks = 1500

local heard = {}
local class = import('/units/UEB2104/UEB2104_script.lua').TypeClass
for _, name in { 'OnPreCreate', 'OnLayerChange', 'OnCreate' } do
    local event, shipped = name, class[name]
    class[event] = function(self, new, old)
        table.insert(heard, old and event .. ' ' .. old .. '>' .. new or event)
        return shipped(self, new, old)
    end
end
local function sequence()
    local text = table.concat(heard, ', ')
    heard = {}
    return text
end
local function site(size, water)
    for z = 40, 984 - size, 8 do
        for x = 40, 984 - size, 8 do
            local good = true
            for dz = 0, size, 4 do
                for dx = 0, size, 4 do
                    local ground, surface = GetTerrainHeight(x + dx, z + dz), GetSurfaceHeight(x + dx, z + dz)
                    if water then good = surface - ground >= 5
                    else good = surface == ground and math.abs(ground - GetTerrainHeight(x, z)) < 2 end
                    if not good then break end
                end
                if not good then break end
            end
            if good then return x + size / 2, z + size / 2 end
        end
    end
    error('no site')
end

ForkThread(function()
    WaitTicks(1)
    local x, z = site(40, true)
    local at_sea = CreateUnitHPR('ueb2104', 'ARMY_1', x, 0, z, 0, 0, 0)
    local text = sequence()
    gate.row(text == 'OnPreCreate, OnLayerChange None>Water, OnCreate', 'created at sea: ' .. text)

    x, z = site(40, false)
    local engineer = CreateUnitHPR('uel0105', 'ARMY_1', x - 5, 0, z, 0, 0, 0)
    engineer:SetBuildRate(1000)
    IssueBuildMobile({ engineer }, { x, GetSurfaceHeight(x, z), z }, 'ueb2104', {})
    for _ = 1, 200 do
        if engineer.UnitBeingBuilt then break end
        WaitTicks(1)
    end
    local ashore = engineer.UnitBeingBuilt
    text = sequence()
    gate.row(text == 'OnPreCreate, OnLayerChange None>Land, OnCreate', 'built ashore: ' .. text)
    for _ = 1, 600 do
        if ashore:GetFractionComplete() == 1 then break end
        ArmyBrains[1]:GiveResource('Mass', 1000)
        ArmyBrains[1]:GiveResource('Energy', 10000)
        WaitTicks(1)
    end
    WaitTicks(20)
    gate.row(at_sea:IsIntelEnabled('Vision') and ashore:IsIntelEnabled('Vision'), 'both see')
    -- Vanilla's scripts never switch water vision off for a unit that starts on land.
    local faf = ashore.Blueprint ~= nil
    gate.row(at_sea:IsIntelEnabled('WaterVision') and (not faf or not ashore:IsIntelEnabled('WaterVision')),
        'water vision: ' .. tostring(at_sea:IsIntelEnabled('WaterVision')) .. ' at sea, '
        .. tostring(ashore:IsIntelEnabled('WaterVision')) .. ' ashore')
    gate.done()
end)
