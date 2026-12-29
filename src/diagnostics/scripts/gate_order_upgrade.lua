-- Orders an upgrade of the selected unit as the construction panel does.
return function(name)
    IssueCommand('UNITCOMMAND_Script', {TaskName = 'EnhanceTask', Enhancement = name}, true)
end
