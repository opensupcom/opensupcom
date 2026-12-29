-- How many ticks a unit may take for an enhancement: three times what its blueprint says, and 200 more.
return function(blueprint, enhancement)
    local bp = __blueprints[blueprint]
    local entry = bp.Enhancements[enhancement]
    local time = entry and entry.BuildTime or 0
    return math.ceil(time / (bp.Economy.BuildRate or 1) * 10) * 3 + 200
end
