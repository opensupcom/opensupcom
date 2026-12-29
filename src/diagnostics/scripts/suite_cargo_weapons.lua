-- How many weapons the cargo has, and how many of them know that they are on a transport.
local weapons, on_transport = 0, 0
for _, unit in rawget(_G, '__osc_cv_tr'):GetCargo() or {} do
    for i = 1, unit:GetWeaponCount() do
        local weapon = unit:GetWeapon(i)
        if weapon then
            weapons = weapons + 1
            if weapon.onTransport then
                on_transport = on_transport + 1
            end
        end
    end
end
return weapons, on_transport
