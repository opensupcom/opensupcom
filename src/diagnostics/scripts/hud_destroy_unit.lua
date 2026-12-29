return function(id)
    local unit = GetEntityById(id)
    if unit then
        unit:Destroy()
    end
end
