-- The background of FAF's dialogs, made of nine pictures: all are there, and the corners have their own size.
local UIUtil = import('/lua/ui/uiutil.lua')
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local content = Group(GetFrame(0))
LayoutHelpers.AtLeftTopIn(content, GetFrame(0), 400, 300)
LayoutHelpers.SetDimensions(content, 300, 200)
-- As popup.lua does it.
local bg = UIUtil.CreateNinePatchStd(GetFrame(0),
              '/scx_menu/lan-game-lobby/dialog/background/')
LayoutHelpers.FillParentFixedBorder(bg, content, 64)

local vars = {'Left','Top','Right','Bottom','Width','Height'}
for _, p in {'center','tl','tr','bl','br','l','r','t','b'} do
    local c = rawget(bg, p)
    assert(c, 'nine-patch piece missing: '..p)
    for _, v in vars do
        assert(pcall(function() return c[v]() end),
               'nine-patch piece '..p..' cannot resolve '..v)
    end
    assert(c.BitmapWidth() > 0 and c.BitmapHeight() > 0,
           'nine-patch piece '..p..' has no texture dimensions'
           ..' — it will not draw')
end

-- The corners are outside of the box, touch it, and have the size of their
-- pictures.
assert(bg.tl.Right() == bg.Left() and bg.tl.Bottom() == bg.Top(),
       'top-left corner is not cornered on the patch')
assert(bg.tr.Left() == bg.Right() and bg.tr.Bottom() == bg.Top(),
       'top-right corner is not cornered on the patch')
assert(bg.bl.Right() == bg.Left() and bg.bl.Top() == bg.Bottom(),
       'bottom-left corner is not cornered on the patch')
assert(bg.br.Left() == bg.Right() and bg.br.Top() == bg.Bottom(),
       'bottom-right corner is not cornered on the patch')
for _, p in {'tl','tr','bl','br'} do
    local c = bg[p]
    assert(c.Width() == c.BitmapWidth()
           and c.Height() == c.BitmapHeight(),
           'corner '..p..' is not drawn at its native size')
end
