-- Two transports in the air that take three units each on board: __osc_cv_tr with __osc_cv_cargo,
-- and __osc_cv_tr2. The attach and detach functions of the first and its cargo count their calls
-- and keep their errors. Returns what carries what, and how many passengers the first one gets.

-- By the category, as the scripts do it. bp.Transport.AirClass says that something can be carried.
local function is_transport(bp)
    for _, category in bp.Categories or {} do
        if category == 'TRANSPORTATION' then return true end
    end
    return false
end

-- A transport comes down only where its MaxSlope lets it, and on a hillside the cargo has a long
-- way to go there.
local function is_level(x, z)
    local height = GetTerrainHeight(x, z)
    for dx = -8, 56, 4 do
        for dz = -8, 12, 4 do
            local ground = GetTerrainHeight(x + dx, z + dz)
            if math.abs(ground - height) > 1 or GetSurfaceHeight(x + dx, z + dz) - ground > 0.01 then
                return false
            end
        end
    end
    return true
end

local function level_ground()
    for x = 96, 768, 8 do
        for z = 96, 768, 8 do
            if is_level(x, z) then return x, z end
        end
    end
    error('no level ground')
end

local transports, passengers = {}, {}
for _, bp in __blueprints do
    if type(bp) == 'table' and bp.Physics then
        if bp.Physics.MotionType == 'RULEUMT_Air' and is_transport(bp) then
            table.insert(transports, bp.BlueprintId)
        elseif bp.Physics.MotionType == 'RULEUMT_Land' and (bp.Transport == nil
                or bp.Transport.TransportClass == nil
                or bp.Transport.TransportClass == 1) then
            table.insert(passengers, bp.BlueprintId)
        end
    end
end
table.sort(transports)
table.sort(passengers)
if not transports[1] or not passengers[1] then error('no transport/cargo blueprint') end

local x, z = level_ground()
local ground = GetTerrainHeight(x, z)
local function transport_and_cargo(at_x)
    local transport = CreateUnitHPR(transports[1], 1, at_x, ground + 25, z, 0, 0, 0)
    local cargo = {}
    for i = 1, 3 do
        local unit = CreateUnitHPR(passengers[1], 1, at_x + i * 3, ground, z + 3, 0, 0, 0)
        if unit then table.insert(cargo, unit) end
    end
    return transport, cargo
end
local transport, cargo = transport_and_cargo(x)

-- The function that adds up the cargo in FAF now kills it as well, so it gets this one.
local transport2, cargo2 = transport_and_cargo(x + 40)
if transport2 and table.getn(cargo2) > 0 then
    IssueTransportLoad(cargo2, transport2)
    rawset(_G, '__osc_cv_tr2', transport2)
end

-- The global `count` says how often the method was called, and count .. '_err' its last error.
local function watch(unit, method, count)
    local old = unit[method]
    unit[method] = function(self, ...)
        rawset(_G, count, rawget(_G, count) + 1)
        if old then
            local ok, why = pcall(old, self, unpack(arg))
            if not ok then rawset(_G, count .. '_err', tostring(why)) end
        end
    end
end
for _, count in {'__osc_cv_attach', '__osc_cv_detach', '__osc_cv_tattach'} do
    rawset(_G, count, 0)
    rawset(_G, count .. '_err', 'none')
end
__osc_cv_hasoa = 0
for _, unit in cargo do
    if type(unit.OnAttachedToTransport) == 'function' then
        __osc_cv_hasoa = __osc_cv_hasoa + 1
    end
    watch(unit, 'OnAttachedToTransport', '__osc_cv_attach')
    watch(unit, 'OnDetachedFromTransport', '__osc_cv_detach')
end
-- This one the engine has to call. FAF's passes it on to the cargo.
watch(transport, 'OnTransportAttach', '__osc_cv_tattach')

IssueTransportLoad(cargo, transport)
rawset(_G, '__osc_cv_tr', transport)
rawset(_G, '__osc_cv_cargo', cargo)
return transports[1] .. ' carrying ' .. passengers[1], table.getn(cargo)
