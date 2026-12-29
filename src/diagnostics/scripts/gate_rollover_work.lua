-- What the unit under the mouse works on ('focus' or 'focusUpgrade'): its blueprint, whether there is both,
-- and whether the unit panel writes how much of it is done.
return function(kind)
    local info = GetRolloverInfo()
    local view = import('/lua/ui/game/unitview.lua')
    view.UpdateWindow(info)
    local work = info[kind]
    local part = kind == 'focus' and work.health / work.maxHealth or info.workProgress
    return work.blueprintId .. ' ' .. tostring(info.focus ~= nil and info.focusUpgrade ~= nil) .. ' ' ..
        tostring(view.controls.actionText:GetText() == string.format('%d%%', part * 100))
end
