-- Where the middle of a button beside the build icons is; nothing if it cannot be clicked.
return function(name)
    local button = import('/lua/ui/game/construction.lua').controls[name]
    if not button or button:IsHidden() or button:IsDisabled() then return end
    return button.Left() + button.Width() / 2, button.Top() + button.Height() / 2
end
