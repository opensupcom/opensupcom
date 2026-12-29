-- Sets an option as the options dialog does.
return function(key, value)
    local item = import('/lua/options/optionslogic.lua').FindOptionItem(key)
    item.set(item.key, value, false)
end
