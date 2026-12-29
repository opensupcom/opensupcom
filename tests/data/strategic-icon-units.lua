-- For the picture of the icons: units of vanilla with different icons, far enough apart that no
-- two overlap, because each is looked at by its pixels.
local ids = {
    'uel0001', 'uel0201', 'uel0105', 'ueb0101',
    'ueb1103', 'ueb3101', 'uea0101', 'ues0103',
}

__osc314_units = {}
local x0 = 200
local z0 = 200
for i, id in ipairs(ids) do
    local col = math.mod(i - 1, 4)
    local row = math.floor((i - 1) / 4)
    local x = x0 + col * 34
    local z = z0 + row * 34
    local y = GetSurfaceHeight(x, z)
    local unit = CreateUnit(id, 1, x, y, z, 0, 0, 0)
    table.insert(__osc314_units, unit)
end
LOG('[osc314] staged ' .. table.getn(__osc314_units) .. ' units for the icon capture')
