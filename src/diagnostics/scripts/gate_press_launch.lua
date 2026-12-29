-- Clicks the button that the label belongs to. False if none of its parents is one.
local control = rawget(_G, '__launch_label')
while control do
    if type(rawget(control, 'OnClick')) == 'function' then
        LOG('Launch button found, firing OnClick')
        control.OnClick(control)
        return true
    end
    control = control:GetParent()
end
return false
