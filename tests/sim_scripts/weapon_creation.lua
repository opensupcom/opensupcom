-- A unit's weapons exist, and have run their own OnCreate, before the unit's OnCreate runs,
-- which may reach for them there.
gate.want = 6

local heard
local function listen(owner, method, what)
    local shipped = owner[method]
    owner[method] = function(self, a, b, c)
        if heard then table.insert(heard, what) end
        return shipped(self, a, b, c)
    end
end
local function said() return heard and table.concat(heard, ' ') or '' end

ForkThread(function()
    WaitTicks(1)
    local brain = ArmyBrains[1]
    local sx, sz = brain:GetArmyStartPos()
    local commander = brain:GetListOfUnits(categories.COMMAND, false)[1]
    WaitTicks(60)
    local class = import('/units/ueb2101/ueb2101_script.lua').TypeClass
    listen(class, 'OnPreCreate', 'pre')
    listen(class, 'OnLayerChange', 'layer')
    listen(class, 'OnCreate', 'unit')
    local label = __blueprints.ueb2101.Weapon[1].Label
    listen(class.Weapons[label], 'OnCreate', 'weapon')

    heard = {}
    local x, z = sx + 30, sz + 30
    local tower = CreateUnitHPR('ueb2101', 'ARMY_1', x, GetSurfaceHeight(x, z), z, 0, 0, 0)
    gate.row(said() == 'pre layer weapon unit', 'a finished tower hears: ' .. said())
    tower:Destroy()
    WaitTicks(3)

    heard = {}
    local site
    for d = 8, 30, 2 do
        if not site and brain:CanBuildStructureAt('ueb2101', { sx + d, 0, sz + 8 }) then site = { sx + d, 0, sz + 8 } end
    end
    IssueClearCommands({ commander })
    IssueBuildMobile({ commander }, site, 'ueb2101', {})
    for _ = 1, 200 do
        if commander.UnitBeingBuilt then break end
        WaitTicks(1)
    end
    gate.row(said() == 'pre layer weapon unit', 'one that is being built hears: ' .. said())
    heard = nil

    -- What a unit script does to its weapons in OnCreate, on shipped units.
    local function shipped(id, dx)
        local unit = CreateUnitHPR(id, 'ARMY_1', sx + dx, GetSurfaceHeight(sx + dx, sz - 20), sz - 20, 0, 0, 0)
        return unit
    end
    local acu = shipped('ual0001', 20)
    local dampener = acu:GetWeaponByLabel('ChronoDampener')
    gate.row(dampener and dampener.AimControl ~= nil or not dampener:GetBlueprint().Turreted,
        'the Aeon commander has its dampener')
    gate.row(not acu:CanBuild('uab1201') and acu:CanBuild('uab1101'),
        'it may build a Tech 1 power plant (' .. tostring(acu:CanBuild('uab1101')) .. ') and no Tech 2 one ('
        .. tostring(acu:CanBuild('uab1201')) .. ')')
    local sniper = shipped('xsl0305', 30)
    WaitTicks(2)
    gate.row(sniper:GetWeaponByLabel('MainGun') and sniper:GetWeaponByLabel('SniperGun'), 'the sniper bot has both its guns')
    -- FAF gives this one's first weapon no Label, and files its weapons by it.
    local truck = shipped('uel0104', 40)
    local first = truck:GetWeapon(1)
    gate.row(first.Label and (not truck.WeaponInstances or truck.WeaponInstances[truck:GetWeaponCount()]),
        'the anti-air truck has its ' .. truck:GetWeaponCount() .. ' weapons, the first labelled "' .. tostring(first.Label) .. '"')
    gate.done()
end)
