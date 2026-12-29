-- Puts two Czars into the air, each with a collision detector on its bones ("a;b;c"), and counts in globals
-- what the detectors report and what the script does then. Only the first one's looks for the ground: the
-- second is as a walking unit's feet have it, and must not report it.
return function(x, y, z, bones)
    for _, counter in {'__cd_n', '__cd_exit', '__cd_badtype', '__cd_badname', '__cd_dup', '__cd_origran',
                       '__cd_origerr', '__cd_dmg', '__cd_dmgamt', '__cd_dmgrad', '__cd_posok', '__cd_posbad',
                       '__cd2_n', '__cd_hasorig'} do
        rawset(_G, counter, 0)
    end
    rawset(_G, '__cd_errmsg', '')
    rawset(_G, '__cd_seen', {})
    rawset(_G, '__cd_want', {})
    local first = CreateUnit('uaa0310', 1, x, y, z)
    local second = CreateUnit('uaa0310', 1, x + 60, y, z)
    rawset(_G, '__cd_u', first)
    rawset(_G, '__cd_u2', second)

    -- FAF's script may do no damage at all.
    rawset(_G, '__cd_realDA', DamageArea)
    rawset(_G, 'DamageArea', function(instigator, at, radius, amount, kind, friendly, self_damage)
        if instigator == __cd_u then
            __cd_dmg = __cd_dmg + 1
            __cd_dmgamt = __cd_dmgamt + (amount or 0)
            __cd_dmgrad = radius or 0
        end
        return __cd_realDA(instigator, at, radius, amount, kind, friendly, self_damage)
    end)

    first:SetHealth(first, first:GetMaxHealth())
    local shipped = first.OnAnimTerrainCollision
    if type(shipped) == 'function' then __cd_hasorig = 1 end
    first.OnAnimTerrainCollision = function(self, bone, hit_x, hit_y, hit_z)
        __cd_n = __cd_n + 1
        if type(bone) ~= 'string' then __cd_badtype = __cd_badtype + 1 end
        local name = tostring(bone)
        if not __cd_want[name] then __cd_badname = __cd_badname + 1 end
        if __cd_seen[name] then __cd_dup = __cd_dup + 1 end
        __cd_seen[name] = true
        -- At the bone and not at the middle of the hull, because that is where the damage is done.
        local at = self:GetPosition(bone)
        local dx, dz = at[1] - hit_x, at[3] - hit_z
        if dx * dx + dz * dz < 1 then
            __cd_posok = __cd_posok + 1
        else
            __cd_posbad = __cd_posbad + 1
        end
        if shipped then
            local ran, why = pcall(shipped, self, bone, hit_x, hit_y, hit_z)
            if ran then
                __cd_origran = __cd_origran + 1
            else
                __cd_origerr = __cd_origerr + 1
                __cd_errmsg = tostring(why)
            end
        end
    end
    first.OnNotAnimTerrainCollision = function()
        __cd_exit = __cd_exit + 1
    end
    second:SetHealth(second, second:GetMaxHealth())
    second.OnAnimTerrainCollision = function()
        __cd2_n = __cd2_n + 1
    end

    rawset(_G, '__cd_det', CreateCollisionDetector(first))
    rawset(_G, '__cd_det2', CreateCollisionDetector(second))
    for bone in string.gfind(bones, '[^;]+') do
        __cd_want[bone] = true
        __cd_det:WatchBone(bone)
    end
    __cd_det:EnableTerrainCheck(true)
    __cd_det:Enable()
    __cd_det2:WatchBone('Attachpoint01')
    __cd_det2:Enable()
end
