-- The mesh that the shipped scripts name for the mark of an order, or the flag and the cross.
return function(order)
    local mesh = import('/lua/ui/game/commandmeshes.lua').commandMeshResources[order]
    return mesh and mesh[1] or '/meshes/game/flag02d_lod0.scm /meshes/game/crosshair02d_lod0.scm'
end
