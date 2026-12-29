-- The tooltip of a build button is as wide the tenth time as the first, with several blueprints in turn,
-- because their texts differ. And every control in it can be laid out.
local UVD = import('/lua/ui/game/unitviewDetail.lua')
-- Only if nobody has built it: the second time the module would lose its View.
if not rawget(UVD, 'View') then
    UVD.SetupUnitViewLayout(GetFrame(0))
end
local View = UVD.View
assert(View, 'unitviewDetail has no View')

local ids = {}
for _, id in {'ueb0101','ueb2101','ueb1101','ueb2104'} do
    if __blueprints and __blueprints[id] then
        table.insert(ids, id)
    end
end
assert(table.getn(ids) >= 2,
       'need >=2 blueprints to vary the rollover content, got '
       ..table.getn(ids))

local first
for i = 1, 10 do
    local id = ids[math.mod(i - 1, table.getn(ids)) + 1]
    UVD.Show(__blueprints[id], nil, id)
    local w = View.Description.Value[1].Width()
    first = first or w
    assert(w == first,
           'description box width drifted on show #'..i..' ('..id
           ..'): '..tostring(first)..' -> '..tostring(w))
end

local seen, bad = {}, {}
local vars = {'Left','Top','Right','Bottom','Width','Height'}
local function walk(c, path, depth)
    if depth > 6 or seen[c] then return end
    seen[c] = true
    if type(c.Left) == 'table' and type(c.Left.Set) == 'function' then
        for _, v in vars do
            if not pcall(function() return c[v]() end) then
                table.insert(bad, path..'.'..v)
                break
            end
        end
    end
    for k, v in c do
        if type(v) == 'table' and k ~= '_parent' then
            walk(v, path..'.'..tostring(k), depth + 1)
        end
    end
end
walk(View, 'View', 0)
assert(table.getn(bad) == 0,
       'unresolvable layouts in the rollover tooltip: '
       ..table.concat(bad, ' '))
