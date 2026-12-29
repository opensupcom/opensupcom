-- Opens the build tab, and leaves the icons that its cells show in __m1_build.
local controls = import('/lua/ui/game/construction.lua').controls
controls.constructionTab:SetCheck(true)
local shown = {}
for _, cell in pairs(controls.choices.Items) do
    if cell.Icon and not cell:IsHidden() then
        table.insert(shown, cell.Icon)
    end
end
rawset(_G, '__m1_build', shown)
