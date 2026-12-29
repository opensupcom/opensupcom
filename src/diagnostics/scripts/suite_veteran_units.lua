-- A tank that is to kill a building of the second army, and another tank that kills nothing:
-- __osc_vf_killer, __osc_vf_victim and __osc_vf_bystander. __osc_vf_onkilledunit counts the calls
-- of OnKilledUnit.
local function make(id, army, x)
    return CreateUnit(id, army, x, GetSurfaceHeight(x, 128), 128)
end
local killer, victim, bystander = make('uel0201', 1, 128), make('ueb1103', 2, 138), make('uel0201', 1, 148)
if not killer or not victim or not bystander then error('CreateUnit failed') end
rawset(_G, '__osc_vf_killer', killer)
rawset(_G, '__osc_vf_victim', victim)
rawset(_G, '__osc_vf_bystander', bystander)

-- In the class where it is defined; there is no global `Unit`.
local function class_with(method, object)
    local class = getmetatable(object) and getmetatable(object).__index
    while type(class) == 'table' do
        if rawget(class, method) then return class end
        local above = getmetatable(class)
        class = above and above.__index
    end
    error(method .. ' not found in class chain')
end
rawset(_G, '__osc_vf_onkilledunit', 0)
local class = class_with('OnKilledUnit', killer)
local old = rawget(class, 'OnKilledUnit')
class.OnKilledUnit = function(self, ...)
    rawset(_G, '__osc_vf_onkilledunit', rawget(_G, '__osc_vf_onkilledunit') + 1)
    return old(self, unpack(arg))
end
