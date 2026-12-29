-- Whether the blueprint has the two enhancements, whether the first commander has them already, and what
-- IssueScript is: "1|1|0|0|function".
return function(blueprint, first, second)
    local offered = __blueprints[blueprint] and __blueprints[blueprint].Enhancements or {}
    local function digit(value) return value and '1' or '0' end
    return digit(offered[first]) .. '|' .. digit(offered[second]) .. '|' ..
        digit(__osc_enh1:HasEnhancement(first)) .. '|' .. digit(__osc_enh1:HasEnhancement(second)) .. '|' ..
        type(IssueScript)
end
