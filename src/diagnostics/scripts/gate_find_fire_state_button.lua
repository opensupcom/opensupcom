-- Where the middle of the button for holding fire is, or of the entry with that name in its popup.
return function(entry)
    local button = nil
    for _, columns in import('/lua/ui/game/orders.lua').controls.orderButtonGrid._items do
        for _, control in columns do
            if control and control._order == 'RULEUCC_RetaliateToggle' then button = control end
        end
    end
    if button and entry ~= '' then
        local popup = button._popup
        button = nil
        for _, control in popup and popup.buttons or {} do
            if control.info.id == entry then button = control end
        end
    end
    if not button then return end
    return button.Left() + button.Width() / 2, button.Top() + button.Height() / 2
end
