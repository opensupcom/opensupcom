-- In which state the script of the defender's weapon is: ChangeState makes the state the metatable of the
-- weapon.
if not __osc_d then return 'nounit' end
if __osc_d:GetWeaponCount() < 1 then return 'weapons=0' end
local weapon = __osc_d:GetWeapon(1)
if not weapon then return 'w1=NIL' end
local state = '?'
for _, name in {'IdleState', 'RackSalvoFireReadyState', 'RackSalvoFiringState', 'RackSalvoChargeState',
                'RackSalvoReloadState', 'WeaponUnpackingState', 'WeaponPackingState', 'DeadState'} do
    if weapon[name] == getmetatable(weapon) then state = name end
end
return state .. '/canFire=' .. tostring(weapon.WeaponCanFire)
