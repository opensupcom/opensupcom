-- Which upgrade a unit has in a slot, as the interface knows it.
return function(id, slot)
    local installed = import('/lua/enhancementcommon.lua').GetEnhancements(id)
    return installed and installed[slot] or ''
end
