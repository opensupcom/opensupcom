-- For the picture of the fog of war: a commander of army 1, and two enemy tanks, one in its
-- sight and one not. Both are further away than 26, which is as far as the tank shoots (the
-- commander: 22), so nobody shoots and both are still there in the last picture. On dry, level
-- ground, away from every start.
local x, z = 740, 240
local own = CreateUnit('uel0001', 1, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
-- Its sight is 40 here, so that the nearer tank is well inside it and still out of range. Set
-- by hand, because CreateUnit does not do that at once.
own:InitIntel(1, 'Vision', 40)
own:EnableIntel('Vision')
local nearOffset = 33 -- > 26 (no weapon reaches), < 40 (inside vision)
local farOffset = 55  -- > 40 (outside vision), and > 26 as well
local nearX = x + nearOffset
local farX = x + farOffset
local nearEnemy = CreateUnit(
    'uel0101', 2, nearX, GetSurfaceHeight(nearX, z), z, 0, 0, 0)
local farEnemy = CreateUnit(
    'uel0101', 2, farX, GetSurfaceHeight(farX, z), z, 0, 0, 0)
LOG('[osc-fow] staged own=1 enemy=2 blueprint=uel0101 vision=40 near='
    .. nearOffset .. ' far=' .. farOffset
    .. ' (both beyond the 26-ogrid weapon envelope)')
