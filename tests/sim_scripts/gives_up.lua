-- A weapon with ReTargetOnMiss hears where its shots end. When more than ten in a row have met
-- something else, and neither side has moved, it leaves that target and takes another (exe
-- 0x005e0100).
-- An enemy building right in front, with walls before it, and another one to the side. What the
-- walls stop differs with the game, so it is asked: a gun that never hits the first turns to
-- the second if its blueprint says so, and every other stays.
gate.want = 4
gate.ticks = 9000

local CX, CZ, ground = 512, 512, 40

local function tough(id, army, dx, dz)
    local u = CreateUnitHPR(id, army, CX + dx, ground, CZ + dz, 0, 0, 0)
    u:SetMaxHealth(1e7)
    u:SetHealth(u, 1e7)
    return u
end

-- The gun, the two buildings, how often each was hit, and all there is.
local function scene(id)
    local s = { hits = {}, all = {}, says = false }
    s.gun = tough(id, 'ARMY_1', 0, 0)
    for i = 1, s.gun:GetWeaponCount() do
        local w = s.gun:GetWeapon(i)
        if not s.weapon or w:GetBlueprint().ReTargetOnMiss then s.weapon = w end
        s.says = s.says or w:GetBlueprint().ReTargetOnMiss
    end
    for i = -3, 3 do table.insert(s.all, tough('ueb5101', 'ARMY_2', i, 10)) end
    s.near, s.far = tough('ueb1101', 'ARMY_2', 0, 13), tough('ueb1101', 'ARMY_2', -17, 0)
    for i, u in { s.near, s.far } do
        local n, old = i, u.OnDamage
        s.hits[n] = 0
        u.OnDamage = function(self, ...)
            s.hits[n] = s.hits[n] + 1
            return old(self, unpack(arg))
        end
    end
    table.insert(s.all, s.gun)
    table.insert(s.all, s.near)
    table.insert(s.all, s.far)
    return s
end

local function clear(s)
    for _, u in s.all do if not u:BeenDestroyed() then u:Destroy() end end
    WaitTicks(5)
end

-- Has it had the building for a target within so many ticks?
local function takes(s, building, ticks)
    for _ = 1, ticks do
        if s.weapon:GetCurrentTarget() == building then return true end
        WaitTicks(1)
    end
    return false
end

ForkThread(function()
    WaitTicks(1)
    for _, u in GetUnitsInRect(Rect(0, 0, 1024, 1024)) or {} do
        if not EntityCategoryContains(categories.COMMAND, u) then u:Destroy() end
    end
    for _, p in GetReclaimablesInRect(Rect(CX - 60, CZ - 60, CX + 60, CZ + 60)) or {} do p:Destroy() end
    FlattenMapRect(CX - 60, CZ - 60, 120, 120, ground)
    WaitTicks(2)

    local turned, stayed, wrong = '', '', ''
    for _, id in { 'ueb2101', 'uab2101', 'urb2101', 'xsb2101', 'url0202', 'ueb2301' } do
        local s = scene(id)
        local first = takes(s, s.near, 50)
        local leaves = takes(s, s.far, 300)
        local blocked = s.hits[1] == 0
        if not first or leaves ~= (blocked and s.says or false) then
            wrong = wrong .. ' ' .. id .. (first and '' or ' did not begin with the first')
        elseif leaves then
            turned = turned .. ' ' .. id
        else
            stayed = stayed .. ' ' .. id
        end
        clear(s)
    end
    gate.row(turned ~= '', 'who hits nothing but walls takes the other building:' .. turned)
    gate.row(stayed ~= '' and wrong == '', 'who hits, or is not told to, stays:' .. stayed .. '; wrong:' .. wrong)

    -- What it has given up it leaves alone until one of the two has moved.
    local s = scene('url0202')
    takes(s, s.far, 300)
    s.far:Destroy()
    WaitTicks(5)
    gate.row(s.hits[1] == 0 and not takes(s, s.near, 100), 'with nobody else there it does not begin again')
    IssueMove({ s.gun }, { CX + 4, ground, CZ })
    gate.row(takes(s, s.near, 100), 'but it does from another place')
    clear(s)
    gate.done()
end)
