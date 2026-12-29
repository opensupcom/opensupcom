-- Gives an army plenty of everything; some guns need energy to fire.
return function(army, mass, energy)
    local brain = GetArmyBrain(army)
    brain:GiveStorage('ENERGY', energy)
    brain:GiveResource('ENERGY', energy)
    brain:GiveStorage('MASS', mass)
    brain:GiveResource('MASS', mass)
end
