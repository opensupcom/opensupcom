-- A picture between two edges is stretched. SetNewTexture must not set Width to a number, because that would
-- replace the function of the layout.
local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local b = Bitmap(GetFrame(0))
-- A narrow piece for the middle
local file = '/textures/ui/uef/game/construct-panel/construct-panel_bmp_m3.dds'
b:SetTexture(file)
local natural = b.Width()
b.Left:Set(100)
b.Right:Set(900)
LayoutHelpers.ResetWidth(b)
local stretched = b.Width()
-- The texture again, as bitmap.lua does it
b:SetTexture(file)
local after = b.Width()
b:Destroy()
local width = GetTextureDimensions(file)
assert(natural == width and width < 800, 'unpinned width should be that of '
       .. 'the picture, ' .. tostring(width) .. ', got ' .. tostring(natural))
assert(stretched == 800, 'edge-pinned width should be Right-Left = 800, got '
       .. tostring(stretched))
assert(after == 800, 're-applying the texture must NOT clobber the '
       .. 'edge-pinned width; got ' .. tostring(after))
