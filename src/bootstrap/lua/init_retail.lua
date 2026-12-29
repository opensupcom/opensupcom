-- The init file for Forged Alliance without FAF, for retail has none: its list of archives is
-- within the program. Written for this repository. Run by the engine's own init state and not
-- by the setup screen, so in bootstrap.manifest it is an `init` entry.

path = {}

-- One more folder or archive, and the place where the engine shows it.
local function put(source, place)
    path[table.getn(path) + 1] = { mountpoint = place, dir = source }
end

-- The engine sets `fa_path` before. Not InitFileDir, because this file is not in the game's
-- folder.
local game = fa_path

-- The archives of the game in retail's order; later ones win. All of them at '/'.
local archives = {
    'ambience', 'editor', 'effects', 'env',
    'lua', 'meshes', 'mods', 'mohodata', 'moholua', 'objects',
    'projectiles', 'props', 'schook', 'skins', 'textures', 'units',
}

for i = 1, table.getn(archives) do
    put(game .. '/gamedata/' .. archives[i] .. '.scd', '/')
end

-- The languages. Which of them are there depends on the installation, and the others are passed
-- over.
local locales = { 'loc_US', 'loc_DE', 'loc_ES', 'loc_FR', 'loc_IT', 'loc_RU' }
for i = 1, table.getn(locales) do
    put(game .. '/gamedata/' .. locales[i] .. '.scd', '/')
end

-- Loose files last, so that they win.
put(game .. '/maps', '/maps')
put(game, '/')

-- The hooks of retail, from schook.scd.
hook = { '/schook' }
