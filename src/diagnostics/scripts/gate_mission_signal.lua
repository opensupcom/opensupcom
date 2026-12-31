-- The buttons below the objectives with which a player directs a mission's groups: how many can be seen, the
-- middle of the first, and which mode the interface waits for a click in.
local count, x, y = 0
for _, squad in import('/lua/ui/game/objectives2.lua').controls.squads or {} do
    if not squad.btn:IsHidden() then
        count = count + 1
        x = x or squad.btn.Left() + squad.btn.Width() / 2
        y = y or squad.btn.Top() + squad.btn.Height() / 2
    end
end
return count, x, y, import('/lua/ui/game/commandmode.lua').GetCommandMode()[1]
