-- What OpenSupcom's own boxes in the game's screens are made of. They look like the setup screen and not
-- like the game, so that nobody takes them for a part of it: /opensupcom has the pictures and the font of
-- that screen. app/own_box.hpp hands this table to the script of a box.
local UIUtil = import('/lua/ui/uiutil.lua')
local Group = import('/lua/maui/group.lua').Group
local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Button = import('/lua/maui/button.lua').Button

local look = {
    text = 'ffd6dde6', dim = 'ff86909e', accent = 'ff4fb4ee', warning = 'ffd8a64b', ok = 'ff6ec07e',
    -- FAF has an option that enlarges the interface, and scales the letters by itself.
    scaled = rawget(import('/lua/maui/layouthelpers.lua'), 'ScaleNumber') or function(number) return number end,
}
local scaled = look.scaled

function look.put(control, left, top, right, bottom)
    control.Left:Set(left)
    control.Top:Set(top)
    control.Right:Set(right)
    control.Bottom:Set(bottom)
    control.Width:Set(function() return control.Right() - control.Left() end)
    control.Height:Set(function() return control.Bottom() - control.Top() end)
end

function look.picture(parent, name)
    local it = Bitmap(parent)
    it:DisableHitTest()
    if name then
        it:SetTexture('/opensupcom/' .. name .. '.png', 0)
    end
    return it
end

-- Nine pictures make a box, as in shell_raster.cpp. Returns what puts another nine in their place.
function look.frame(box, corner)
    local x = { box.Left, function() return box.Left() + corner end,
                function() return box.Right() - corner end, box.Right }
    local y = { box.Top, function() return box.Top() + corner end,
                function() return box.Bottom() - corner end, box.Bottom }
    local parts = {}
    for row, names in ipairs({ { 'ul', 'horz_um', 'ur' }, { 'vert_l', 'm', 'vert_r' }, { 'll', 'lm', 'lr' } }) do
        for column, name in ipairs(names) do
            local part = look.picture(box)
            look.put(part, x[column], y[row], x[column + 1], y[row + 1])
            parts[name] = part
        end
    end
    return function(family)
        for name, part in pairs(parts) do
            part:SetTexture('/opensupcom/' .. family .. '_' .. name .. '.png', 0)
        end
    end
end

function look.words(parent, words, size, color)
    local it = UIUtil.CreateText(parent, words, size, 'Chakra Petch')
    it:SetColor(color)
    it:DisableHitTest()
    it.Depth:Set(function() return parent.Depth() + 5 end)
    return it
end

-- Its place is the caller's to say. C++ knows it by its name.
function look.box(parent)
    local box = Group(parent, 'OpenSupcom')
    box:DisableHitTest()
    -- Half as large as their pixels, so that each is one of a Retina screen.
    look.frame(box, scaled(8))('panel_brd')
    -- One picture for all four corners, turned round for three of them.
    local bend = scaled(16)
    for _, corner in ipairs({ { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } }) do
        local right, low = corner[1], corner[2]
        local accent = look.picture(box, 'panel_corner_accent')
        accent:SetUV(right, low, 1 - right, 1 - low)
        accent.Depth:Set(function() return box.Depth() + 2 end)
        look.put(accent, function() return right == 0 and box.Left() or box.Right() - bend end,
            function() return low == 0 and box.Top() or box.Bottom() - bend end,
            function() return accent.Left() + bend end, function() return accent.Top() + bend end)
    end
    return box
end

-- At the left of a box, in the middle of its height.
function look.emblem(box, side)
    local emblem = look.picture(box, 'opensupcom-emblem')
    emblem.Depth:Set(function() return box.Depth() + 5 end)
    look.put(emblem, function() return box.Left() + scaled(10) end,
        function() return math.floor((box.Top() + box.Bottom() - side) / 2) end,
        function() return emblem.Left() + side end, function() return emblem.Top() + side end)
    return emblem
end

-- With `label` as its field, in the middle of it.
function look.button(box, name, words)
    local button = Button(box, nil, nil, nil, nil, 'UI_Menu_MouseDown_Sml', 'UI_Menu_Rollover_Sml')
    button:SetName(name)
    button.Depth:Set(function() return box.Depth() + 5 end)
    local label = look.words(button, words, 12, look.text)
    button.label = label
    -- The game's button changes one picture of its own; ours has nine.
    local family = look.frame(button, scaled(5))
    button.SetTexture = function(self, which) family(which) end
    button:SetNewTextures('button_up_brd', 'button_down_brd', 'button_over_brd', 'button_dis_brd')
    button:ApplyTextures()
    label.Left:Set(function() return math.floor(button.Left() + (button.Width() - label.Width()) / 2) end)
    label.Top:Set(function() return math.floor(button.Top() + (button.Height() - label.Height()) / 2) end)
    return button
end

return look
