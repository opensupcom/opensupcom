-- An interceptor in the air. True if it is there.
return function(x, z)
    __osc_wplane = CreateUnit('uea0102', 1, x, 40, z, 0, 0, 0, 1)
    return __osc_wplane ~= nil
end
