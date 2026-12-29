-- Opens one of the tabs with upgrades, and leaves its cells in __m1_buttons and their icons in
-- __m1_icons.
return function(tab_number)
    local controls = import('/lua/ui/game/construction.lua').controls
    local icons, buttons = {}, {}
    local tab = controls.tabs[tab_number]
    if not tab:IsDisabled() then
        tab:SetCheck(true)
        for _, cell in pairs(controls.choices.Items) do
            if not cell:IsHidden() and cell.Data and cell.Data.type == 'enhancement' then
                table.insert(icons, cell.Icon)
                table.insert(buttons, cell)
            end
        end
    end
    rawset(_G, '__m1_icons', icons)
    rawset(_G, '__m1_buttons', buttons)
end
