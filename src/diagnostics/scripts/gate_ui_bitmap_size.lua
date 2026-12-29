-- BitmapWidth and BitmapHeight answer without `self`: the construction panel's layout calls them like that.
local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local b = Bitmap(GetFrame(0))
local file = '/textures/ui/uef/game/construct-panel/construct-panel_bmp_l.dds'
b:SetTexture(file)
-- As FAF's construction panel asks
local w, h = b.BitmapWidth(), b.BitmapHeight()
-- And as retail's does, by way of a lazyvar
local lazy = b.BitmapWidth
local lw = lazy()
b:Destroy()
-- The file less a border of one texel on each side (exe 0x00448120).
local fw, fh = GetTextureDimensions(file, 0)
assert(w == fw - 2 and h == fh - 2 and w > 0,
       'dot-style BitmapWidth/Height of a file of ' .. tostring(fw) .. 'x'
       .. tostring(fh) .. ': ' .. tostring(w) .. 'x' .. tostring(h))
assert(lw == w,
       'the bare function must work as a lazyvar compute, got '
       .. tostring(lw))
