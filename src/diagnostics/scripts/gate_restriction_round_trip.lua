-- Restricts UEF's land factories of the second tier for the first army as the lobby does, and lifts it
-- again: whether `blueprint` was restricted before, during and after it.
return function(blueprint)
    local loaded, game = pcall(import, '/lua/game.lua')
    -- With rawget, because a module looks in _G as well, where an unknown name raises an error.
    if not loaded or not game or not rawget(game, 'AddRestriction') then return 'ABSENT' end
    local factories = categories.UEF * categories.LAND * categories.TECH2 * categories.FACTORY
    local before = game.IsRestricted(blueprint, 1)
    game.AddRestriction(factories, 1)
    local during = game.IsRestricted(blueprint, 1)
    game.RemoveRestriction(factories, 1)
    local after = game.IsRestricted(blueprint, 1)
    return tostring(before) .. '|' .. tostring(during) .. '|' .. tostring(after)
end
