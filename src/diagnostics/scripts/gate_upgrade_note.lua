-- What FAF calls an upgrade in its notes about it. Nothing in the original game, which has no notes.
return function(blueprint, upgrade)
    if not DiskGetFileInfo('/lua/ui/notify/defaultmessages.lua') then return end
    local faction = string.lower(__blueprints[blueprint].FactionCategory)
    return import('/lua/ui/notify/defaultmessages.lua').defaultMessages[faction][upgrade]
end
