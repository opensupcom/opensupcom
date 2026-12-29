-- Whether the metatable of the unit is the TypeClass of the script at that path: 'ok', or what is wrong.
-- import() returns the same table every time.
return function(path)
    if not __osc_tc then return 'no unit' end
    local module = import(path)
    if type(module) ~= 'table' then return 'import failed' end
    local class = rawget(module, 'TypeClass')
    if type(class) ~= 'table' then return 'module has no TypeClass' end
    if getmetatable(__osc_tc) ~= class then return 'metatable ~= TypeClass' end
    return 'ok'
end
