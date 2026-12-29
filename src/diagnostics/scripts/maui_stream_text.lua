-- A text that types itself out, as __m12.
return function(words, per_second)
    local text = import('/lua/ui/uiutil.lua').CreateText(GetFrame(0), '', 14, 'Arial')
    text.Left:Set(0)
    text.Top:Set(0)
    text:StreamText(words, per_second)
    rawset(_G, '__m12', text)
end
