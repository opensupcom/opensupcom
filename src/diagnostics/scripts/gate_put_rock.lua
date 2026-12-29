-- Makes a rock beside the player's commander that is worth 30 mass and 15 energy, of a kind that the map
-- has. Keeps both in a global and returns which part of its health the rock has.
local commander = ArmyBrains[GetFocusArmy()]:GetListOfUnits(categories.COMMAND, false)[1]
local at = commander:GetPosition()
local x, z = at[1] + 3, at[3]
local blueprint
for _, prop in GetReclaimablesInRect(Rect(0, 0, 1024, 1024)) do
    if IsProp(prop) and prop.MaxMassReclaim and prop.MaxMassReclaim > 0 then
        blueprint = prop:GetBlueprint().BlueprintId
        break
    end
end
local rock = CreatePropHPR(blueprint, x, GetSurfaceHeight(x, z), z, 0, 0, 0)
rock.MaxMassReclaim, rock.MaxEnergyReclaim, rock.TimeReclaim = 30, 15, 10 -- FAF's names
rock.MassReclaim, rock.EnergyReclaim, rock.ReclaimTimeMassMult = 30, 15, 10 -- and vanilla's
rock.ReclaimTimeEnergyMult = 10
rawset(_G, '__up_e5', { commander, rock })
return rock:GetHealth() / rock:GetMaxHealth()
