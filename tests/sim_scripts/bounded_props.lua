-- A prop with AddBoundedProp(priority), which vanilla gives to its wrecks, is one of a thousand
-- at the most. For one more the least goes, and of equals the one that has been there longest
-- (exe 0x0068b6c0).
gate.want = 4
gate.ticks = 200

ForkThread(function()
    WaitTicks(1)
    local props = {}
    local function add(priority)
        local prop = CreateProp({ 100 + math.mod(table.getn(props), 40), 0, 100 + table.getn(props) / 40 }, '/props/DefaultWreckage/DefaultWreckage_prop.bp')
        prop:AddBoundedProp(priority)
        table.insert(props, prop)
    end
    local function gone()
        local list = ''
        for i, prop in props do if prop:BeenDestroyed() then list = list .. ' ' .. i end end
        return list
    end
    add(7) add(3.5) -- which counts as 4
    WaitTicks(1)
    add(4)
    -- Vanilla's map has wrecks of its own, which count.
    while table.getn(props) < 1100 and gone() == '' do add(100) end
    local n = table.getn(props)
    gate.row(gone() == ' 2' and n > 900 and n <= 1001, 'for the last of ' .. n .. ' the least and oldest goes:' .. gone())
    add(1)
    WaitTicks(2)
    gate.row(gone() == ' 2 3', 'then the next:' .. gone())
    add(50)
    WaitTicks(2)
    gate.row(gone() == ' 2 3 ' .. n + 1, 'then the one that was less than all others:' .. gone())
    -- One that is gone for another reason makes room.
    props[1]:Destroy()
    WaitTicks(2)
    add(100)
    WaitTicks(2)
    gate.row(gone() == ' 1 2 3 ' .. n + 1, 'and where one has gone there is room:' .. gone())
    gate.done()
end)
