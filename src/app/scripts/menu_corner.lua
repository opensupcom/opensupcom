-- OpenSupcom's own box in a corner of the main menu, whose button leads to the setup screen. A child of the
-- menu's own group, so that it is hidden with the menu behind the lobby and the options, and goes with it.
return function(look, menu, title, playing, change)
    local scaled, put = look.scaled, look.put
    local screen = menu:GetRootFrame()
    local box = look.box(menu)
    local side = scaled(48)
    local emblem = look.emblem(box, side)
    local name = look.words(box, title, 14, look.accent)
    local what = look.words(box, playing, 12, look.text)
    local button = look.button(box, 'OpenSupcom change', 'Change...')
    button.OnClick = change

    -- At the left, above the line that runs along the bottom, where both games have nothing.
    local margin, border = scaled(12), scaled(40)
    local column = function() return emblem.Right() + scaled(10) end
    put(box, function() return screen.Left() + margin end,
        function() return name.Top() - scaled(9) end,
        function() return math.max(name.Right(), what.Right()) + margin end,
        function() return screen.Bottom() - border end)
    put(button, column, function() return button.Bottom() - scaled(20) end,
        function() return button.Left() + button.label.Width() + scaled(20) end,
        function() return box.Bottom() - scaled(10) end)
    what.Left:Set(column)
    what.Bottom:Set(function() return button.Top() - scaled(6) end)
    what.Top:Set(function() return what.Bottom() - what.Height() end)
    name.Left:Set(column)
    name.Bottom:Set(function() return what.Top() end)
    name.Top:Set(function() return name.Bottom() - name.Height() end)
end
