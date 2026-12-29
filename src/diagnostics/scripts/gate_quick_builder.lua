-- Sets how fast a unit builds, and has it upgrade itself or make another unit.
return function(id, rate, upgrade, product)
    local unit = GetEntityById(id)
    unit:SetBuildRate(rate)
    if upgrade then IssueUpgrade({unit}, upgrade) end
    if product then IssueBuildFactory({unit}, product, 1) end
end
