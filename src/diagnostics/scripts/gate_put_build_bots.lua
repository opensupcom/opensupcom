-- Three drones of a Cybran builder, with something to build.
local army = GetFocusArmy()
__b20_builder = CreateUnit('url0105', army, 140, 25, 140, 0, 0, 0)
__b20_target = CreateUnit('urb1101', army, 146, 25, 146, 0, 0, 0)
__b20_bots = import('/lua/EffectUtilities.lua').SpawnBuildBots(__b20_builder, __b20_target, 3, TrashBag())
__b20_best = {}
