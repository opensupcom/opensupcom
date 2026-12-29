-- What the layout has set for the size of a text stays when the text or the font changes, and a text without
-- a layout of its own gets its height from the font.
local Text = import('/lua/maui/text.lua').Text
local UIUtil = import('/lua/ui/uiutil.lua')
local t = Text(GetFrame(0))
t.Left:Set(100)
t.Top:Set(50)
t.Width:Set(function() return 386 end)
t:SetText('a considerably longer string than the one after it')
assert(t.Width() == 386,
       'SetText re-pinned a scripted Width (got '..t.Width()..')')
t:SetText('hi')
assert(t.Width() == 386,
       'a shorter SetText shrank the scripted Width to '..t.Width())

-- What the layout has set for Height has to survive SetText and SetFont. With a
-- number of its own, because SetText could set the font's height again and nobody
-- would notice.
t.Height:Set(function() return 123 end)
t:SetText('a considerably longer string than the one after it')
assert(t.Height() == 123,
       'SetText re-pinned a scripted Height (got '..t.Height()..')')
t:SetFont(UIUtil.bodyFont, 36)
assert(t.Height() == 123,
       'SetFont re-pinned a scripted Height (got '..t.Height()..')')

-- And one without a layout of its own gets its height from the font.
local t2 = Text(GetFrame(0))
t2.Left:Set(100)
t2.Top:Set(50)
t2:SetFont(UIUtil.bodyFont, 12)
local small = t2.Height()
t2:SetFont(UIUtil.bodyFont, 36)
local large = t2.Height()
assert(small > 0,
       'an unscripted Height did not resolve at 12pt (got '..
       tostring(small)..') — empty population, not a pass')
assert(large > small,
       'an unscripted Height does not follow the font: 12pt gave '
       ..small..' and 36pt gave '..large)
