-- Orders enhancements from the commander in that global, one after the other and without clearing in
-- between, as the platoons' scripts do.
return function(global, ...)
    local unit = rawget(_G, global)
    IssueStop({unit})
    IssueClearCommands({unit})
    for i = 1, arg.n do
        IssueScript({unit}, {TaskName = 'EnhanceTask', Enhancement = arg[i]})
    end
end
