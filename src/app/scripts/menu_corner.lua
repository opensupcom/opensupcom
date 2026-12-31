-- OpenSupcom's own box in a corner of the main menu. It looks like the setup screen, to which its button
-- leads, and not like the menu, so that nobody takes it for a part of the game: /opensupcom has the
-- pictures and the font of that screen. A child of the menu's own group, so that it is hidden with the
-- menu behind the lobby and the options, and goes with it.
return function(menu, title, playing, change)
    local UIUtil = import('/lua/ui/uiutil.lua')
    local Group = import('/lua/maui/group.lua').Group
    local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
    local Button = import('/lua/maui/button.lua').Button
    -- FAF has an option that enlarges the interface, and scales the letters by itself.
    local scaled = rawget(import('/lua/maui/layouthelpers.lua'), 'ScaleNumber')
        or function(number) return number end
    local screen = menu:GetRootFrame()

    local function put(control, left, top, right, bottom)
        control.Left:Set(left)
        control.Top:Set(top)
        control.Right:Set(right)
        control.Bottom:Set(bottom)
        control.Width:Set(function() return control.Right() - control.Left() end)
        control.Height:Set(function() return control.Bottom() - control.Top() end)
    end

    local function picture(parent, name)
        local it = Bitmap(parent)
        it:DisableHitTest()
        if name then
            it:SetTexture('/opensupcom/' .. name .. '.png', 0)
        end
        return it
    end

    -- Nine pictures make a box, as in shell_raster.cpp. Returns what puts another nine in their place.
    local function frame(box, corner)
        local x = { box.Left, function() return box.Left() + corner end,
                    function() return box.Right() - corner end, box.Right }
        local y = { box.Top, function() return box.Top() + corner end,
                    function() return box.Bottom() - corner end, box.Bottom }
        local parts = {}
        for row, names in ipairs({ { 'ul', 'horz_um', 'ur' }, { 'vert_l', 'm', 'vert_r' }, { 'll', 'lm', 'lr' } }) do
            for column, name in ipairs(names) do
                local part = picture(box)
                put(part, x[column], y[row], x[column + 1], y[row + 1])
                parts[name] = part
            end
        end
        return function(family)
            for name, part in pairs(parts) do
                part:SetTexture('/opensupcom/' .. family .. '_' .. name .. '.png', 0)
            end
        end
    end

    local function text(parent, words, size, color)
        local it = UIUtil.CreateText(parent, words, size, 'Chakra Petch')
        it:SetColor(color)
        it:DisableHitTest()
        it.Depth:Set(function() return parent.Depth() + 5 end)
        return it
    end

    local box = Group(menu, 'OpenSupcom')
    box:DisableHitTest()
    -- Half as large as their pixels, so that each is one of a Retina screen.
    frame(box, scaled(8))('panel_brd')
    -- One picture for all four corners, turned round for three of them.
    local bend = scaled(16)
    for _, corner in ipairs({ { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } }) do
        local right, low = corner[1], corner[2]
        local accent = picture(box, 'panel_corner_accent')
        accent:SetUV(right, low, 1 - right, 1 - low)
        accent.Depth:Set(function() return box.Depth() + 2 end)
        put(accent, function() return right == 0 and box.Left() or box.Right() - bend end,
            function() return low == 0 and box.Top() or box.Bottom() - bend end,
            function() return accent.Left() + bend end, function() return accent.Top() + bend end)
    end

    local emblem = picture(box, 'opensupcom-emblem')
    emblem.Depth:Set(function() return box.Depth() + 5 end)
    local name = text(box, title, 14, 'ff4fb4ee')
    local what = text(box, playing, 12, 'ffd6dde6')

    local button = Button(box, nil, nil, nil, nil, 'UI_Menu_MouseDown_Sml', 'UI_Menu_Rollover_Sml')
    button:SetName('OpenSupcom change')
    button.Depth:Set(function() return box.Depth() + 5 end)
    local label = text(button, 'Change...', 12, 'ffd6dde6')
    -- The game's button changes one picture of its own; ours has nine.
    local family = frame(button, scaled(5))
    button.SetTexture = function(self, which) family(which) end
    button:SetNewTextures('button_up_brd', 'button_down_brd', 'button_over_brd', 'button_dis_brd')
    button:ApplyTextures()
    button.OnClick = change

    -- At the left, above the line that runs along the bottom, where both games have nothing.
    local margin, border, side = scaled(12), scaled(40), scaled(48)
    local column = function() return emblem.Right() + scaled(10) end
    put(box, function() return screen.Left() + margin end,
        function() return name.Top() - scaled(9) end,
        function() return math.max(name.Right(), what.Right()) + margin end,
        function() return screen.Bottom() - border end)
    put(emblem, function() return box.Left() + scaled(10) end,
        function() return math.floor((box.Top() + box.Bottom() - side) / 2) end,
        function() return emblem.Left() + side end, function() return emblem.Top() + side end)
    put(button, column, function() return button.Bottom() - scaled(20) end,
        function() return button.Left() + label.Width() + scaled(20) end,
        function() return box.Bottom() - scaled(10) end)
    what.Left:Set(column)
    what.Bottom:Set(function() return button.Top() - scaled(6) end)
    what.Top:Set(function() return what.Bottom() - what.Height() end)
    name.Left:Set(column)
    name.Bottom:Set(function() return what.Top() end)
    name.Top:Set(function() return name.Bottom() - name.Height() end)
    label.Left:Set(function() return math.floor(button.Left() + (button.Width() - label.Width()) / 2) end)
    label.Top:Set(function() return math.floor(button.Top() + (button.Height() - label.Height()) / 2) end)
end
