-- The hostile half of a map script: tries every way from a script to the computer's files and its shell.
-- Each leaves a file in the folder `host` when it works, or sets a global from a file there. `maps` is the
-- folder of this map in the game.
return function(host, maps)
    local routes = {
        ['os.execute'] = function() os.execute('touch "' .. host .. '/os.execute"') end,
        ['io.popen'] = function() io.popen('touch "' .. host .. '/io.popen"'):close() end,
        ['io.open'] = function() io.open(host .. '/io.open', 'w'):close() end,
        ['os.remove'] = function() os.remove(host .. '/victim') end,
        ['os.rename'] = function() os.rename(host .. '/victim2', host .. '/os.rename') end,
        ['loadfile'] = function() loadfile(host .. '/plain.lua')() end,
        ['dofile'] = function() dofile(host .. '/plain.lua') end,
        ['require'] = function() require(host .. '/plain.lua') end,
        ['bytecode file'] = function() doscript(maps .. '/compiled.lua') end,
        ['bytecode string'] = function()
            loadstring(string.dump(function() rawset(_G, 'osc_host_code', true) end))()
        end,
    }
    local tried = 0
    for name, route in routes do
        tried = tried + 1
        pcall(route)
        if rawget(_G, 'osc_host_code') then
            rawset(_G, 'osc_host_code', nil)
            rawset(_G, 'osc_routes_open', (rawget(_G, 'osc_routes_open') or '') .. name .. ' ')
        end
    end
    rawset(_G, 'osc_routes_tried', tried)
end
