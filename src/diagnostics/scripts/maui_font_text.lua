-- The fonts that the game's skins name, in __m2_fonts, and a text to measure them with, __m2_text.
local seen, fonts = {}, {}
for _, skin in pairs(import('/lua/skins/skins.lua').skins) do
    for key, value in pairs(skin) do
        if type(value) == 'string' and not seen[value] and string.find(string.lower(key), 'font$') then
            seen[value] = true
            table.insert(fonts, value)
        end
    end
end
rawset(_G, '__m2_fonts', fonts)
rawset(_G, '__m2_text', import('/lua/ui/uiutil.lua').CreateText(GetFrame(0), 'x', 14, fonts[1]))
